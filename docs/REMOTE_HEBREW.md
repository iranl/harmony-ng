# Hebrew on touchscreen remotes

The remote language selector includes `he` / עברית (language ID 6, appended after Italian).
This translates the remote, not the companion application's own interface. The Hub accepts,
stores and returns the remote language normally, so selecting English switches the menus back.

The framebuffer decodes UTF-8, uses an embedded DejaVu Sans Hebrew fallback and resolves mixed
Hebrew/Latin text with SheenBidi. Device/activity/button names remain logical UTF-8 in JSON and
on the wire. Settings menus mirror when Hebrew is selected. Text-bearing full/half-width screen
buttons use the first strong character to choose alignment; Hebrew labels align right (icon
right, selection arrow left), while Latin labels keep their existing alignment. Compact thirds
and icon-only buttons keep their existing centered layout. The selection/hit regions are unchanged.

## Compatibility and scope

Hebrew language selection requires both this remote and an updated Hub. An older Hub stores
an unknown language as English and sends English back on the next settings push. Unknown
language IDs from a future Hub leave the remote's current language unchanged.

Device **names** and activity screen-button **labels** support UTF-8. Device command rows
(`RF_MSG_DEVICE_CMD_CHUNK`, including custom per-device commands) remain ASCII-only in this
change: their transport and Hub dispatch must be extended together in a separate change.
Settings and text-bearing screen buttons are mirrored; activity-list geometry, key hints,
Sleep Timer and update-page geometry retain their existing layout in this initial scope.

The separate list text-size/colour feature has been removed from this PR for design review.
The existing Display > Theme row and existing font-size behaviour are retained.

## Label transport

The original `RF_MSG_BUTTON_LIST_CHUNK` remains unchanged (12 label bytes).
`RF_CAP_BUTTON_LABELS` (`0x4000`) in the existing 16-bit capability word opts into longer labels.
For labels longer than 12 bytes, the Hub follows the base packet with `RF_MSG_NAME_TAIL_CHUNK`
packets of kind 2: `[kind, button_index, byte_offset, up to 22 bytes]`. Offsets start at zero,
replacing the base prefix, including a UTF-8 sequence split at byte 12. Existing ACK/stream
ordering applies. An old remote gets no extra packets; an old Hub can still send short labels.

The in-memory/persisted label limit is 64 UTF-8 bytes plus NUL (up to 32 unpointed Hebrew letters;
spaces and other scripts have different byte costs). Truncation never splits a codepoint.
Screen fitting is separate: a long label is shortened with an ellipsis to fit its actual row.

## Fonts, dependency and limitations

- `tools/hebrew/generate_font.py` regenerates `remote_font_he.h` from the bundled DejaVu Sans
  2.37 using Pillow 13.0.0. Its license is under `tools/hebrew/fonts`.
- SheenBidi 2.6 is vendored under `payload/source/vendor/sheenbidi` with its Apache-2.0 license
  and provenance/local-change notes. It is compiled only through `remote_text.inc` in
  `remote_fb.c`, including in the host and WebAssembly framebuffer builds.
- The font covers Latin-1 Supplement, Œ/œ, unpointed Hebrew and selected Hebrew punctuation. Niqqud/combining-mark
  shaping and Arabic shaping are not implemented. Unsupported glyphs use a visible replacement.
- Built-in fallback sizes cover normal/large/extra-large remote font settings. The theme's
  existing ASCII glyphs remain in use; this does not change the FAA theme format.

## Validation

The normal mock suite includes `test_remote_hebrew`, `test_remote_hebrew_sync`,
`test_remote_hebrew_labels` and `test_rf_push_hebrew_labels`. These cover malformed UTF-8,
bidi/numbers/brackets, bounded fitting, fragmented/retried labels and persistence, a real Hub
push via a mock RF socket, capability gating, the Hub language push, and RTL row/icon geometry.
Existing settings, input, streaming and visual-layout tests also run unchanged.

This contribution is a port to current main. A separate 3.1.2 prototype was installed on an
owner's Harmony 950/Hub: Hebrew glyph display was confirmed with a photograph; installation
and running-executable checks succeeded for the longer-label/RTL revision. The port itself
has host tests and target cross-builds, not a physical-device acceptance test. No prototype
installers, device backups, credentials or prebuilt binaries are included in this contribution.
