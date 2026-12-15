# AppleHubKit

A standalone Swift 6 package for an Apple client talking to a Harmony-NG Hub. It uses Foundation and Security, with optional Bonjour discovery on supported platforms. It has no third-party dependencies, app target, provisioning profile, associated domain or artwork.

Run `swift test` from the package directory on macOS. Tests inject synthetic HTTP responses. They require no Hub, credentials or signing team.

Create one `HubClient` per Hub. Plain hosts and HTTP addresses default to port 8089. Use HTTP only on a trusted network. HTTPS supports a trusted proxy. A host app with an associated password website must pass the URL as `credentialSite` so the client rejects that hostname as a Hub, including alternative ports and trailing dots. The package does not supply or load a password website.

The current Hub accepts usernames shorter than 32 bytes. Session lifetime metadata in `auth/me` is optional. Older Hubs omit it. When present it describes issuance policy. The actual server response determines whether a credential still works.

The RAM estimate and Bonjour TXT records are display hints only. They never authorize sign-in, grant privileges or enable installation.
