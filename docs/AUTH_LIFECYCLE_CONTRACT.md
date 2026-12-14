# Authentication lifecycle contract, version 1

Status: **proposed client contract and test vectors; no firmware policy change**.
Source baseline: **c3b28ae292f6bb945a3160376515eb5909e7fd1e**, Harmony-NG
**4.0.2** (Hub and touchscreen remote UI). The source observations below apply
to that commit. The fixture is an implementation target, not a claim that the
shipping browser, desktop or Apple applications already conform.

The companion [JSON fixture](../tests/fixtures/auth_lifecycle_v1.json) contains
only symbolic state and observed outcomes. The
[reference runner](../tests/test_auth_lifecycle_contract.mjs) uses Node built-ins,
reads that file, and performs no network, USB, RF, keychain or firmware operation:

    node --test tests/test_auth_lifecycle_contract.mjs

## Identities and trust

A **human Hub account** signs in to the selected Hub. This is local Hub login,
not a Logitech/cloud account and not OAuth refresh-token authorization.
An **operator** is the firmware's HTTP role `user`;
an **owner-capable account** has role `admin`.
"Owner" here describes permitted management authority, not a separate ownership
record or proof of legal ownership. A remembered client uses a named,
account-owned personal access token (PAT), not a stored account password.

A **paired RF remote** is a different principal. Its radio pairing is neither
a human login nor an HTTP session/PAT. Ordinary remote operation must not ask
for an account password or depend on an Internet connection. It still needs
the paired, reachable Hub for Hub-mediated commands; cached screens do not
prove that an offline command executed. Cloud-dependent device integrations
may be unavailable even while local RF/IR control remains usable.

| Operation class | HTTP API and event commands with auth enabled | Physical remote target |
| --- | --- | --- |
| Ordinary control | Operator or owner: view activities/state, run/stop an activity, send a control/key, use a sleep timer. Use the existing route policy, not this illustrative list as an allowlist. | Paired remote controls its Hub without a password. No deferred replay after link recovery. |
| Pairing and management | Owner-capable account: change accounts/configuration, pair/unpair equipment/remotes, install plugins, sync configuration, update/reset. An operator gets an explanation and an owner handoff while retaining ordinary control. | **Proposed:** request owner approval on Setup/Companion/browser, or use a documented physical owner-presence action. The remote does not collect or retain owner credentials. |
| Own remembered access | Operators can list/delete their own tokens and create one from a human account login. A PAT does not let an operator mint another PAT. | Not an RF credential or pairing mechanism. |

The HTTP role boundary already exists in
[http_auth.c:973](../payload/source/http_auth.c#L973) and event commands map
to it in [hub_cmd.c:393](../payload/source/hub_cmd.c#L393). It does not imply
per-operation step-up authentication or temporary owner delegation.

**RF management is a documented gap, not a restriction implemented here.**
RF network/BT pairing can call trusted local Hub APIs:
[rf_netpair.c:64](../payload/source/rf_netpair.c#L64),
[rf_btpair.c:256](../payload/source/rf_btpair.c#L256).
A paired remote therefore must not be advertised as a fully scoped, control-only
principal today. Future enforcement needs an explicit owner-approved operation
boundary in the Hub RF bridge; a client dialog alone cannot enforce it.
The existing RF pair window is bounded to 30 seconds
([rf_pairing.c:95](../payload/source/rf_pairing.c#L95)).
Opening a window is not confirmation that a remote paired.

## Source-pinned lifecycle facts

| Credential or operation | Confirmed baseline behavior | Client consequence |
| --- | --- | --- |
| Temporary session | In RAM; 86,400-second lifetime from creation, not sliding; capacity eviction can end it earlier. No refresh-token endpoint. | "Sign in for this session." Preserve a valid session through a legitimate app reload if the app supports that storage mode; revalidate before use. A Hub daemon restart requires a fresh human sign-in. Do not cache/resubmit the password. |
| Remembered PAT | Hash and metadata persisted on Hub; no expiration field at this baseline. New account-owned tokens are limited by their current account role and existence. | "Remember this device" means an explicit PAT and suitable platform storage. It does not mean a perpetual temporary session. Revalidate on restore/reconnect. Never silently downgrade secure storage or mint a new token after rejection. |
| Password/role change | Ends that account's temporary sessions. Password change alone does not revoke PATs. A PAT is capped by its owner's current role; an already open event socket can lose privileges, never gain them in place. | Explain "change password" separately from "revoke device access." Refresh role/capabilities after revalidation. |
| Account removal | Account-owned PATs lose authorization; deletion also removes their records. Legacy ownerless PATs retain their stored role and need separate review. | Do not promise that account deletion revokes every historical token. Rejected credentials become a single sign-in-required state. |
| Sign out / revoke | Session logout destroys that session. PAT deletion is separate; logout is not PAT revocation. | Clear selected local access immediately. Report remote revocation as confirmed only after a conclusive acknowledgement; a network failure leaves it unconfirmed. Provide owner recovery guidance without retaining a password. |
| Authentication disabled | Ordinary HTTP clients receive admin authority; login success in this mode does not prove an account password was checked. New PAT creation is refused. Toggling auth ends temporary sessions. | Show "Hub authentication is off." Do not represent this as owner sign-in or create remembered access. Existing unprotected-mode behavior is outside these role fixtures and remains unchanged. |
| RF restart / unpair | A saved radio binding/config can survive a remote UI restart. Explicit unpair clears pairing/configuration through the RF path. | Recheck link state; no password prompt. Show a distinct unpaired state after a confirmed unpair, without replaying controls. |
| Reset / replacement | Reset/import paths have different effects. Auth import ends sessions. Remote software reset can retain radio pairing; Hub reset behavior differs between stock kernel and Linux 6.18. A data wipe alone is not evidence of radio-bond erasure. | Reset and ownership transfer require a separate checklist. A confirmed reset clears selected local login; treat radio ownership as unknown until checked. A new/changed Hub must not receive the prior Hub's credentials automatically. |

Sources:
[http_auth.h:12](../payload/source/http_auth.h#L12),
[http_auth.c:280](../payload/source/http_auth.c#L280),
[http_auth.c:344](../payload/source/http_auth.c#L344),
[http_auth.c:455](../payload/source/http_auth.c#L455),
[http_api_auth.c:81](../payload/source/http_api_auth.c#L81),
[http_api_auth.c:182](../payload/source/http_api_auth.c#L182),
[http_api_auth.c:297](../payload/source/http_api_auth.c#L297),
[http_api_auth.c:688](../payload/source/http_api_auth.c#L688),
[ws_server.c:595](../payload/source/ws_server.c#L595),
[http_api_backup.c:566](../payload/source/http_api_backup.c#L566),
[remote_state.c:270](../payload/source/remote/remote_state.c#L270),
[remote_rf.c:202](../payload/source/remote/remote_rf.c#L202),
[Hub reset guide](FIRST_INSTALL_HUB.md#6-factory-reset--returning-to-stock),
[remote reset guide](FIRST_INSTALL_REMOTE.md#7-factory-reset--reverting-to-stock-firmware).

"Scoped device access" currently means account/role-constrained PAT access or
radio pairing, not arbitrary per-device/action cryptographic scopes. Browser
local storage is not equivalent to an OS credential vault. A client lacking a
suitable persistent store should offer session-only access and explain that
limit. Do not include passwords, bearer material, token URLs or raw auth
responses in logs, diagnostics, analytics, accessible labels or ordinary UI.

## One state model for API and event connections

Both channels must share the selected Hub, active credential, and a local
credential epoch. Increment the epoch on replacement login, restore, local
sign-out or Hub selection change. Results from an old epoch cannot clear or
authorize the new session. Epoch is a client correlation value, not a wire
field and not a substitute for Hub identity verification. Adapters must also
ignore callbacks from retired sockets or probe attempts within the same epoch;
their transport instance IDs remain private implementation details. A late
successful probe cannot restore a credential already rejected or removed.

1. Restore a candidate credential only for its selected Hub/profile. Keep
   controls unavailable while verifying it. A discovery name/unit ID is not
   cryptographic proof; apply the platform's existing identity/origin checks.
   Credential-store locked/cancelled is a local recovery state, not a 401.
2. A successful authenticated probe updates the role and refreshes a read-only
   state snapshot before presenting current state. Establish a fresh event
   connection using the same credential. Do not replay queued control commands
   or an operation with an uncertain outcome.
3. A generic event close (including a bare browser policy close) is not proof
   of bad credentials. Stop that connection, discard pending controls and
   coalesce one HTTP auth probe. Native handshake 401 or a protected API 401
   for the current credential is a confirmed rejection. An auth-off probe is
   handled separately; a 200 response alone is not proof of human sign-in.
4. After confirmed rejection, pause API polling and event reconnect together,
   remove only the rejected selected credential, and show one accessible
   sign-in prompt. Repeated failures of that epoch do not reopen it. Known
   session lifetime expiry has the same outcome; it never triggers a silent
   password submission. A 403 is not a login failure: explain the unavailable
   action and preserve valid ordinary control.
5. Timeout, offline, 429 and transient service errors do not delete a saved
   credential. Use bounded backoff, honor retry guidance, and let the user
   retry/cancel. Explicit user login failure can update the existing form;
   do not open another dialog. The fixture abstracts timers and transport
   errors as normalized observations, not literal HTTP response payloads.
6. Sign-out must distinguish local removal from remote revocation. Attempt
   session logout for a session and own-PAT deletion for remembered access.
   A completion callback is correlated to the sign-out epoch. A late callback
   cannot change a replacement sign-in. No remote sign-out claim covers
   separately provisioned SSH keys, plugin credentials or RF pairing.

The Hub rechecks established event credentials periodically (60 seconds) and
when its auth generation changes, before dispatch/snapshots:
[hub_ws.c:123](../payload/source/hub_ws.c#L123),
[ws_server.c:542](../payload/source/ws_server.c#L542).
This is not a measured end-to-end revocation latency guarantee.

## Fixture format and adoption

The JSON's `baseline` describes source facts; `cases` describes
the proposed client outcomes. Each case merges its `initial` fields into
`initial_states[model]`, then applies steps in order.
`expect` is a partial projection of the resulting state; compare every
listed key. `ready` means authentication readiness; adapters track snapshot
freshness separately and label cached data stale until refreshed.
`effects` is the exact ordered list of symbolic one-shot
effects for that step. Empty effects means no new side effect. Effects contain
no command payloads, addresses, credential values or wire formats.

Model `http` is an adapter contract. `signed_in` means an already
verified auth-enabled login/PAT handoff; `accepted` means a successful
auth-enabled probe. `rejected` means confirmed rejection of that epoch,
not a raw socket close. `management_forbidden` is a 403 for an owner
operation. `session_elapsed` is a known temporary-session deadline.
Do not invent PAT TTLs. `pending_controls` represents local work that
must be discarded, never replayed. Effects that request logout/revocation
need the old credential captured privately by the adapter just for that
request; it is never a fixture field or ordinary log output.

Model `rf_target` is explicitly **future design**, especially the owner
handoff. Events such as `owner_window_opened`, `pair_confirmed`,
`unpair_confirmed` and `reset_confirmed` are abstract,
already-authorized outcomes. They do not exercise or authenticate an RF
protocol. `credential: none` is invariant throughout.

Browser, Rust/desktop and Apple adapters can read this same JSON, map their
stubbed transport/store/UI observations to these events, and compare their
state projection and effects. The reference reducer is test-only; do not ship
it as an authorization engine. Passing this runner validates the consistency
of the vectors and reference model, **not production conformance**. Each
surface still needs adapter tests against the actual shipped implementation.
Do not edit the frozen frontend to claim coverage of the shipped browser.

## Consistent UX and recovery

| Surface | Proposed prompt and interaction | Recovery |
| --- | --- | --- |
| Browser / Companion | "Sign in to [Hub]" with labelled username/password, show/hide, keyboard submission, a clear session/remember choice where supported, and one inline error. Use a dialog name, logical focus order, focus containment/return and announced status. | "Connection lost - retrying" preserves access; "Session ended - sign in again" follows confirmed rejection. Backoff is cancellable. A management 403 says "Owner access required" without discarding ordinary control. |
| Desktop / Apple | Same semantics, native secure storage for remembered PATs, no plaintext fallback. Explain credential-store unlock/cancel separately. | Preserve selected Hub and valid credentials across app restarts. On Hub identity change, offer "Choose Hub" without sending saved secrets to the replacement. |
| Setup | Separate "Sign in to manage this Hub" from maintenance SSH owner access. Label which authority is missing. | API sign-out does not remove SSH ownership. A restore/reset must state which credentials, radio bindings and backups it affects. |
| Touchscreen remote | Activities and controls remain password-free. Short text plus icon for "Hub unavailable" or "Pair with Hub"; readable at 240x320, usable with physical keys and touch. A future management prompt says "Approve on your owner device" with cancel/back. | No cloud-login screen. Link recovery fetches state; uncertain presses are not replayed. Pairing timeout gives a clear retry path through the owner action. |
| Screenless remote | Keep ordinary mapped keys usable over the established radio pairing. Owner approval occurs on the Hub or owner device. | Pair/unpair and low-link recovery need a documented LED/physical-key flow; do not imply a password can be entered on the remote. |

## Hardware scope, open checks and next firmware slice

The pinned source/docs name Standard Hub O-R0004 (USB 046D:C129) and Pro 2400;
touchscreen Elite/950, Ultimate (2013), Ultimate Home, Touch and Pro 2400;
and stock screenless Companion/Smart Control radio support. Hub/remote UI
version is 4.0.2. The remote install guide pins Logitech base firmware
4.15.330 for Elite/950/Ultimate and records Pro 2400 skin 116 on 10.0.215.
It records an end-to-end Ultimate 2013 test, while Ultimate Home, Touch and
Pro 2400 remote remain physically untested there. Screenless vendor firmware
and CC2544 radio firmware versions are **not pinned by this contract**.
These are source/doc support claims, not new hardware validation:
[README:331](../README.md#supported-remote-hardware),
[remote guide:3](FIRST_INSTALL_REMOTE.md),
[Hub guide:10](FIRST_INSTALL_HUB.md).

A later isolated-spare run should verify session/PAT behavior across daemon,
app and remote sleep/restarts; clock/expiry behavior and event revocation
latency; link-loss recovery without duplicate commands; per-slot unpair and
every supported reset/ownership-transfer path (including radio-chip state);
and touch/key/large-text/readability recovery on each supported model.
Validate RF peer trust and firmware versions separately. No production or
hardware actions are part of this change.

The smallest proposed follow-up firmware patch is **additive lifecycle metadata
on the already protected auth-me response**, derived from existing constants:
a contract version, temporary-session lifetime, absence of PAT automatic expiry,
and whether auth is enabled. Keep the existing fields and authorization guards.
Clients must tolerate missing metadata on older Hubs and must not use it to
grant authority. Do not expose credential material, stored hashes or pretend
there is a refresh grant. Add benign mock response/serialization tests for
auth-enabled session/PAT and auth-disabled modes. This makes the shared
lifecycle discoverable without changing persistent access policy.

Enforcing the future RF owner handoff is a separate reviewed patch. It needs a
bounded, operation-specific owner approval tied to the selected radio slot,
cancel/timeout/restart behavior and capability negotiation with old remotes.
Do not change that boundary until recovery and backward compatibility are
agreed and exercised on an isolated spare. Local processes/plugins retain
trusted authority today ([PLUGINS](PLUGINS.md)); MQTT and the optional legacy
control ingress also have distinct trust boundaries. This contract does not
claim that HTTP sign-in isolates them or revoke their credentials.

## Ground-up auth and recovery alignment

- **Usernames**: All clients, `hub_user.sh`, and `hub_daemon` accept 1–63 ASCII bytes
  from `[A-Za-z0-9_.@+-]` (allowing email-style usernames such as `user+home@example.com`).
  Forms pre-fill `admin` by default so owners recognize local Hub credentials while
  still supporting password-manager or email entries. Legacy 31-byte Hub firmware
  responses (`HTTP 400` mentioning `"32 bytes"`) are surfaced explicitly with firmware
  upgrade / shorter-name guidance, and `GET /api/auth/me` `pat:<label>` checks accept
  both 63-byte and 31-byte Hub truncation.
- **Desktop Setup & Apple Passwords**: Setup unifies Windows, macOS, and Linux around
  `hng-hub-account` (preserving macOS AutoFill and keeping passwords until server
  confirmation). Apple Watch / Vision Pro / TV / iOS / Setup device grant labels are
  recognized uniformly.
- **Owner SSH Lockout Recovery**: Owners with SSH key access can disable web UI auth
  or reset an admin password via `hng hub reset-auth` (with `--disable` or stdin/tty
  password entry so secrets stay off command lines) or Desktop Setup **Recover your Hub
  › Reset Hub web UI sign-in over SSH**.
