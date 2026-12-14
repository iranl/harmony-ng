# Remote control layout choice

The default is the existing standard keypad. The optional **Navigation + playback** layout brings across the two-page design discussed in iranl/harmony-ng#531, building on #538's running remote rather than replacing its command path.

- Navigation contains the D-pad and explicit Page up/down keys when available.
- Playback contains media transport and channel controls.
- Volume down, mute and volume up are outside the switched page, as are Home, Menu, Back and More keys.
- Buttons or horizontal swipes change pages; vertical scrolling remains available. Page changes release held keyboard keys.
- More keys retains upstream's on-screen buttons, number pad, searchable device commands and send log. Wide-screen More keys remain beside the keypad.
- Both layouts use the existing light/dark design tokens and RemoteKey/KeyPress command lifecycle. No activity-start, command-binding or authentication path is replaced.
- The local `remote-layout` preference uses the shared app storage abstraction. It defaults to standard, does not modify hub settings, and works in memory when storage is unavailable.

The separate private Android app retains its Signature appearance and original-style flows as an option. This contribution deliberately does not impose that palette on the rest of the upstream app.

Translations added here are machine translations, marked in the catalogue metadata for review.
