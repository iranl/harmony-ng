# Harmony-NG Password AutoFill

Save one login per Hub in the password manager on your Apple device. Give it a recognizable name such as “Harmony-NG – Living Room”. Use the Hub username (default `admin`; 1 to 63 characters from `A-Z`, `a-z`, `0-9`, `.`, `_`, `@`, `+`, `-`, so email addresses also work) and its current password.

- Add `https://harmony-ng.downwithmusk.ca/` to the login (a replaceable AutoFill association domain placeholder until a dedicated project domain is set up). If you saved the old support page as a URI, replace that URI. Keep your Hub’s local address as a second URI if you use its web console.
- In Bitwarden, use **Host** matching for the local address. iOS keyboard suggestions still use the base domain. If several logins appear, open Bitwarden from the password picker and choose the named Hub. See [Bitwarden URI matching](https://bitwarden.com/help/uri-match-detection/).
- On Apple TV, choose **AutoFill with iPhone** or select **Password** to use the iPhone keyboard. Review the Hub address and username before signing in. Anyone using the TV can use a remembered account.

The association is shared by all Hubs. It lets Apple suggest credentials. It does not authenticate a Hub or distinguish two accounts named `admin`. Never enter a Hub password on the public website. The app submits the form to the selected Hub. Only use HTTP on a trusted network.

## Building and checking

Xcode targets need a signing profile for the app’s exact bundle ID with Associated Domains. For Mac build scripts, set `HNG_MAC_PROFILE` to the matching provisioning profile path and `IDENTITY` to the signing identity. Ad hoc builds can use manual entry. Keep signing material outside Git.

Run `python3 app/apple-passwords/check_domains.py` from the checkout root. Add `--live` to check the [public file](https://harmony-ng.downwithmusk.ca/.well-known/apple-app-site-association) and Apple's copy for the shipping and development app IDs. The [association repository](https://github.com/avias8/harmony-ng-autofill) contains no login form or Hub data.
