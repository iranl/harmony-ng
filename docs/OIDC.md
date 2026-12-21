# Login with OpenID Connect

The app on the Hub (`/app/`) can log in through an OpenID Connect provider such as Keycloak, Authentik or
Authelia, so the people in a home use the accounts they already have and their rights are set
in one place. The local accounts stay: the provider is offered only while authentication is on,
and the password login is always there as a way back in, for example when the provider is down.

How it works and what the Hub checks is in [API.md 11.7](API.md#117-openid-connect-login).

## What you need

- Authentication turned on, with at least one local admin account (Settings, Users).
- A provider reachable from the Hub over **HTTPS** with a certificate the Hub trusts (the CA
  bundle in `/data/harmony/cacert.pem`, which has the public CAs, Let's Encrypt included). Plain
  HTTP is refused: the Hub trusts the ID token because it comes over a verified TLS connection.
- The Hub's clock set (it is, once it reached an NTP server).

## 1. Create the client at the provider

The values are the same for every provider; the steps below are Keycloak's.

1. Clients, Create client: type **OpenID Connect**, client ID for example `harmony-hub`.
2. Capability config: **Standard flow** on, everything else off. Client authentication on gives a
   confidential client with a secret, off a public client; both work, the Hub uses PKCE either way.
3. Login settings, **Valid redirect URIs**: the address you open the Hub's web UI with, plus
   `/api/auth/oidc/callback`, for example `http://192.168.1.100:8089/api/auth/oidc/callback`.
   The Hub shows the right value under Settings, Users and access, Single sign-on (`redirect_uri_hint`). Use one
   address: a login started on another one fails at the provider.
4. Advanced, Proof Key for Code Exchange: **S256**.
5. Roles for the Hub: either groups (Client scopes, `harmony-hub-dedicated`, Add mapper, By
   configuration, **Group Membership**, token claim name `groups`, Full group path off) or realm
   roles (in Keycloak's ID token under `realm_access.roles` once the `roles` scope adds them to
   the ID token).
6. Credentials tab (confidential client only): copy the client secret.

## 2. Settings on the Hub

Settings, Single sign-on, or `PUT /api/auth/oidc/config` as admin:

| Field | Example | Meaning |
|:---|:---|:---|
| `enabled` | `true` | offer the login |
| `issuer` | `https://auth.example.org/realms/home` | exactly as in the provider's discovery document (no trailing `/` for Keycloak) |
| `client_id` | `harmony-hub` | |
| `client_secret` | | only for a confidential client; never shown again |
| `redirect_uri` | `http://192.168.1.100:8089/api/auth/oidc/callback` | the same value as at the provider |
| `scopes` | `profile` | asked for besides `openid`, separated by spaces |
| `username_claim` | `preferred_username` | the account name becomes `oidc:<value>` |
| `role_claim` | `groups` or `realm_access.roles` | dots for nested objects |
| `admin_values` | `["hub-admins"]` | a value here gives the admin role |
| `user_values` | `["family"]` | a value here gives the operator role (`user`) |
| `label` | `Keycloak` | the button text |

```bash
curl -X PUT -u admin -H "Content-Type: application/json" http://192.168.1.100:8089/api/auth/oidc/config -d '{
  "enabled": true,
  "issuer": "https://auth.example.org/realms/home",
  "client_id": "harmony-hub",
  "client_secret": "<secret>",
  "redirect_uri": "http://192.168.1.100:8089/api/auth/oidc/callback",
  "role_claim": "groups",
  "admin_values": ["hub-admins"],
  "user_values": ["family"],
  "label": "Keycloak"
}'
```

Someone whose claims hold no listed value cannot log in (`no_role`). Changing the settings ends
the sessions that were made with the old ones.

## 3. Logging in

The login page shows a button with the label. It goes to the provider and back; the app then
trades a one-time code for a session (24 hours, like a password login).

When something goes wrong the login page names the reason, and the Hub's log (Settings, Logs,
daemon) has the detail, for example `[-] OIDC: login refused (id_token): wrong audience`.

| Reason | Usual cause |
|:---|:---|
| `provider` | issuer wrong or unreachable, certificate not trusted, wrong client secret, redirect URI differs from the one at the provider; after a failure the Hub waits 30 s before asking the provider again |
| `id_token` | client ID differs from the token's audience, or the issuer in the token differs from the one set |
| `no_role` | role claim missing from the ID token (mapper not added to the ID token), or no value listed |
| `state` | the login took longer than 10 minutes, the page was reloaded, it was started on another address or in another browser, or the browser blocks the Hub's cookie |
| `clock` | the Hub's clock is not set yet |

## Limits

- Only the app opened from the Hub in a browser. The legacy web UI, the native apps and scripts keep
  using passwords or personal access tokens,
  and an OpenID Connect session cannot create access tokens.
- No single logout: logging out ends the Hub session, not the one at the provider.
- The settings are not part of the backup bundle; set them again after restoring a backup on a
  new Hub.
