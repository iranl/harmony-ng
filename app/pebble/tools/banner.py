"""Generate the optional 720 x 320 Appstore header with native drawing primitives."""
from PIL import Image, ImageDraw, ImageFont
from pathlib import Path
import sys

scale = 4
ink, mint = '#001C35', '#55FFAA'
im = Image.new('RGB', (720*scale,320*scale), ink)
d = ImageDraw.Draw(im)
def xy(*arg):
    return tuple(round(x * scale) for x in arg)
def words(x, y, text, font, size, color):
    d.text(xy(x,y),text,fill=color,font=ImageFont.truetype(font,size*scale),anchor="lm")
def circle(x,y,r,color):
    d.ellipse(xy(x-r,y-r,x+r,y+r),fill=color)
def rect(x,y,w,h,r,c):
    d.rounded_rectangle(xy(x,y,x+w,y+h),radius=r*scale,fill=c)

fonts = sys.argv[1:] or ['segoeuib.ttf', 'segoeui.ttf']
for r,col in [(237,'#042743'),(191,'#073453'),(148,'#084261')]:
    circle(574,160,r,col)
for y in (104,154,204):
    rect(655,y,16,24,6,mint)
rect(516,-16,116,354,22,'#00142a')
rect(480,51,184,218,34,'#accae0')
rect(485,56,174,208,30,'#00142a')
rect(501,73,142,174,17,'#042743')
for r in [24,38]:
    d.arc(xy(572-r,128-r,572+r,128+r),220,320,fill=mint,width=6*scale)
rect(543,126,58,98,14,'white')
circle(572,154,18,ink)
circle(572,154,9,mint)
for x in (560,584):
    circle(x,192,6,ink)
words(40,79,'PEBBLE    /    REMOTE',fonts[0],17,mint)
words(36,137,'Harmony-NG',fonts[0],55,'white')
words(40,200,'Start a movie. Adjust the volume.',fonts[1],22,'#cee5f5')
words(40,231,'All from your wrist.',fonts[1],22,'#cee5f5')
Path('store').mkdir(exist_ok=True)
im.resize((720,320),Image.Resampling.LANCZOS).save('store/banner.png')
