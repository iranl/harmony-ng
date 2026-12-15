# Harmony-NG for Android

This app connects to Harmony Hubs and devices on your local network. Use it on a trusted network. The Hub’s local web and remote control connections can carry unencrypted data.

## Finding and using a Hub

The app asks the local network for Harmony Hubs. It can save Hub names, addresses, identities and app preferences on this device. The selected Hub receives sign-in requests, commands and changes you confirm. Setup also uses USB and authenticated SSH connections.

## Sign-in and owner access

Sign in once keeps a session in memory. Remembered access uses a separate revocable token for each app mode. Setup and Companion keep separate encrypted records protected by Android Keystore. If secure storage is unavailable you can still sign in once.

Setup can import an existing owner key into protected storage. Keep your original file. A trusted-hosts file lets Setup check the Hub’s SSH identity. Removing the app’s copy does not revoke the original key on a Hub.

## Backups and documents

Settings backups can contain private device and network information. App storage is removed when you clear app data or uninstall. Files you save through the Android document picker remain at the destination you chose. A cloud provider may sync them. The ZIP and its checksum detect damage and do not encrypt the contents.

READYWARE imports are read on this device. Only the chosen device and commands are submitted to your Hub when you save. A copied key or pairing code can be read from the system clipboard. Keep codes and screenshots private.

## Other services

Infrared searches can fetch the public device archive from GitHub. Plugin and firmware checks, downloads, pairing and third-party integrations may contact their respective services. These services can receive network addresses and the requests needed for the selected operation.

## End access

Sign out separately in each mode to remove its saved access and request revocation on the Hub. If the Hub is offline, check its access keys when it becomes reachable. Clearing the app’s storage alone cannot revoke Hub-side credentials.
