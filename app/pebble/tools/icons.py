"""Draw our remote/IR glyph at launcher and store sizes."""
from PIL import Image, ImageDraw
from pathlib import Path

def icon(size, mono=False):
    s = 8 * size
    img = Image.new("RGBA", (s, s))
    d = ImageDraw.Draw(img)
    def box(*coords):
        return tuple(round(v * s / 144) for v in coords)
    ink = '#001C35'
    mint = '#55FFAA'
    if not mono:
        d.rounded_rectangle(box(0,0,144,144), radius=s//4, fill=ink)
    for r in [16, 30]:
        d.arc(box(72-r,52-r,72+r,52+r), 220, 320, fill="white" if mono else mint, width=round(s*.049))
    d.rounded_rectangle(box(46,49,98,126), radius=s//9, fill="white")
    d.ellipse(box(57,58,87,88),fill=((0,0,0,0) if mono else ink))
    if not mono:
        d.ellipse(box(65,66,79,80), fill=mint)
    for x in [62,82]:
        d.ellipse(box(x-5,99,x+5,109),fill=(0,0,0,0) if mono else ink)
    img=img.resize((size,size),Image.Resampling.LANCZOS)
    if mono:
        a=img.getchannel('A').point(lambda p: 255 if p>=100 else 0)
        img=Image.new("RGBA",(size,size),"white")
        img.putalpha(a)
    return img

for size in [25,80,144]:
    path=Path("resources/images/menu.png" if size==25 else f"store/icon-{size}.png")
    path.parent.mkdir(parents=True,exist_ok=True)
    icon(size,size==25).save(path)
