#!/usr/bin/env python3
"""Build USB-only font choices from the original Inter recipes and DejaVu Sans.
Inter uses the project's existing remote_render font exporter and source sizes.
Hebrew fallback banks are never regenerated or modified by this tool.
"""
import argparse, json, struct, subprocess
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont
p = argparse.ArgumentParser()
p.add_argument('--renderer', type=Path, required=True)
p.add_argument('--inter-dir', type=Path, required=True)
p.add_argument('--hebrew-font', type=Path, required=True)
p.add_argument('--out', type=Path, required=True)
a = p.parse_args()
a.out.mkdir(parents=True, exist_ok=True)
root = Path(__file__).resolve().parents[1]
recipes = json.loads((root/'remote/themes/light/sources.json').read_text())['fonts']
hebrew_sizes = dict(main=13, main_large=16, main_xlarge=18, title=16, title_large=18, title_xlarge=22)
for role, recipe in recipes.items():
    face = 'Inter-Medium.ttf' if recipe['source'] == 'inter-medium' else 'Inter-SemiBold.ttf'
    subprocess.run([str(a.renderer), 'font', '--ttf', str(a.inter_dir/face), '--px', str(recipe['px']),
                    '--height', str(recipe['height']), '--baseline', str(recipe['baseline']),
                    '-o', str(a.out/f'remote_font_inter_{role}.faa')], check=True)
    # Only the ASCII companion face; all Hebrew glyphs retain the existing USB banks.
    font = ImageFont.truetype(str(a.hebrew_font), hebrew_sizes[role])
    data, glyphs = bytearray(), bytearray()
    for cp in range(32, 127):
        ch = chr(cp); box = font.getbbox(ch, anchor='ls')
        w, h = box[2]-box[0], box[3]-box[1]
        im = Image.new('L', (w,h))
        ImageDraw.Draw(im).text((-box[0],-box[1]), ch, font=font, fill=255, anchor='ls')
        glyphs.extend(struct.pack('<BBbbBH',w,h,box[0],recipe['baseline']+box[1],round(font.getlength(ch)),len(data)))
        data.extend(im.tobytes())
    assert len(data) <= 65535
    out = b'FAA1'+struct.pack('<BBI',recipe['height'],recipe['baseline'],len(data))+glyphs+data
    (a.out/f'remote_font_hebrew_{role}.faa').write_bytes(out)
