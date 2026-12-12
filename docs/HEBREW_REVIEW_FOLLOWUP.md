# Follow-up to PR #459 review at c0c8975f

The text-size/colour feature has been removed from this PR. The previous combined prototype
is preserved on `razserv2010/harmony-ng:feat/remote-text-appearance-prototype` for separate
work; it is not a revised, merge-ready appearance PR. Display > Theme is again the original
translated, directly selectable row. No device installation is part of this revision.

## Findings

1. Added Latin-1 Supplement and Œ/œ to the six embedded fallback sizes; tests draw accented
   letters and degree signs and distinguish them from the replacement glyph.
2. Notices fit to `FB_WIDTH - 8`, rather than `FB_WIDTH - 26`.
3. Moved `RF_CAP_BUTTON_LABELS` to `0x4000`. Documented the reserved `0x2000`, kind 2,
   the 64-byte label limit and language ID 6 in the protocol reference.
4. Removed the appearance page. Existing languages retain their previous Theme row.
5. Chose the review's deferred-support option: device command rows remain ASCII-only.
   Removed the appearance-specific command-row RTL path and documented this explicitly.
   Device names and activity screen-button labels remain UTF-8 capable.
6. Activity/device name copies use `rf_label_copy`, keeping whole code points at 39 bytes.
   The real Hub push test checks 20-letter Hebrew names truncate to 19 complete letters.
7. Added function/data sections and linker garbage collection to remote_ui. Removed list
   fonts with the appearance feature. Same pinned ARM toolchain: 556,032-byte base versus
   666,596-byte revised remote_ui, including the added Latin glyphs. This is still an increase;
   the saving is not presented as eliminating the cost of Unicode support.
8. Added checks for the actual remote capability report, Hebrew list frames, out-of-order
   and hard-key label fragments, Hub language backup and HTTP API round trips, invalid future
   language IDs, and overlong/surrogate UTF-8. Removed copied icon assertions from the label
   test and the duplicate ui-options suite block.
9. Updated protocol, API, OpenAPI and remote-language documentation. Theme/Back documentation
   matches the original menu again after removing the appearance page.

## Smaller points and design questions

- Unknown language IDs retain the current remote language. The docs now explicitly require
  an updated Hub for Hebrew; an old Hub can reset Hebrew to English on its next push.
- ASCII controls are skipped consistently when measuring and drawing. Paragraph separators
  are normalized to spaces for these single-line labels before bidi and measurement.
- Replaced English-string-keyed `tr_he()` with stable string IDs. Existing English fallback
  text in the other languages is unchanged; no new appearance page needs translation here.
  Wired the previously unused order, brightness, timeout, ON/OFF and update/sync strings.
- Shortened Hebrew Sleep Timer values, including the one-hour case.
- Replaced Debian packaging copyright text with the upstream DejaVu 2.37 LICENSE
  (trailing whitespace removed).
- SheenBidi 2.6 remains in this revision: it was the version used for the prototype, not a
  technical requirement or a claim that 3.1 is unsuitable. Updating it and replacing the
  include-path edits with an unmodified vendor tree remain possible follow-ups. Neither
  change has been represented as completed here.
- The font file stays bundled for reproducible generation, pending the maintainers' preference.
  The existing theme's ASCII fonts remain in use. The separate list-font design is deferred.
- Mirroring of every view is not claimed. Settings and activity screen buttons are covered;
  activity-list geometry, key hints, Sleep Timer and update-page geometry remain as documented.

## Validation performed for this revision

- ARM static remote_ui build with Bootlin 2026.08-1; four changed Hub RF translation units
  compiled with the matching MIPS toolchain. Existing compiler warnings remain.
- Remote power/settings/files/stream/config-limit/haptic/shared-state/visual tests, plus
  the three Hebrew tests and settings-screen geometry tests passed on the host mock.
- Real Hub push and HTTP API tests passed under AddressSanitizer and UndefinedBehaviorSanitizer.
- UTF-8/bidi renderer tests passed under AddressSanitizer and UndefinedBehaviorSanitizer.
- 54 English framebuffer renders (18 views, three font sizes) match the base byte for byte
  with a synthetic fixture and built-in fonts; this does not cover all themes/assets.
- The generated fallback header reproduces byte for byte; OpenAPI YAML parses.

This is targeted validation, not a full-suite or mutation/fuzz rerun. The revised current-main
port has not been tested on physical hardware. WebAssembly was not built locally because
Emscripten is unavailable. CI and maintainer review are still needed.
