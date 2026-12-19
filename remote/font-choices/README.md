# USB font choices

These assets are copied into `remote/bin` and `build/output/remote` by the remote
build, deployed before `remote_ui`, and are not embedded in RF OTA images.
The original `remote_fonts_v1.bin` stays unchanged.

The twelve FAA1 files were generated with `tools/generate_font_choices.py`:

```
python tools/generate_font_choices.py --renderer /path/to/remote_render \
  --inter-dir /path/to/inter-3.19.0/ttf \
  --hebrew-font /path/to/DejaVuSans.ttf --out remote/font-choices
python tools/hebrew/generate_font.py --font /path/to/DejaVuSans-Bold.ttf \
  --binary remote/font-choices/remote_fonts_bold_v1.bin
```

Use DejaVu 2.37 and Pillow 13.0.0. The Inter source faces and role sizes are the
same as `remote/themes/light/sources.json` (Medium and SemiBold). The DejaVu FAA
files are ASCII companion faces only; Hebrew still uses the fallback banks.
`Inter-OFL.txt` and `DejaVu-LICENSE.txt` accompany the generated font data.
Missing or invalid family files fall back to the theme; an absent bold bank
falls back to the original regular bank.
