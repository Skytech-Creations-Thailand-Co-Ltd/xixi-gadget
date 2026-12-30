"""Render original xixi characters directly into XPT2 sprite grids."""
import json
import math
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont
import garden
import lagoon

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'originals'
NAMES = 'Pom Sprig Fenn Nori Fig Pearl Taro Pip Rumi Miso'.split()
ROWS = (7,8,8,4,5,8,6,6,6,8,8)


def frame(i,r,c):
    img = Image.new('RGBA',(96,104))
    d = ImageDraw.Draw(img)
    mood = ('idle','run','run','wave','jump','sad','wait','run','review','idle','idle')[r]
    t = 2*math.pi*c/ROWS[r]
    dx,dy = 0,0
    step = math.sin(t)
    y = 55
    if r >= 9:
        a = math.pi*((r-9)*8+c)/8
        dx,dy = round(3*math.sin(a)), -round(3*math.cos(a))
        step = 0
    elif r in (1,2,7):
        dx = 2
        y -= round(abs(step)*2)
    elif r == 4:
        y -= (0,5,8,5,0)[c]
    elif r == 5:
        dy = 2
    elif r in (6,8):
        dx = (-2,-1,0,1,2,0)[c]
    elif r == 0 and c == 6:
        step = 0
    draw = garden.draw if i < 5 else lagoon.draw
    draw(d,i,48+dx//2,y+dy//2,dx,dy,(r,c) in ((0,2),(5,3)),step,
         (.25,1,.55,.95)[c] if r == 3 else 0,mood)
    if r == 6:
        for j in range(3):
            h = 4 if c//2 == j else 7
            d.ellipse((36+j*10,h,39+j*10,h+3),'#81E3E8')
    if r == 2:
        img = img.transpose(Image.Transpose.FLIP_LEFT_RIGHT)
    return img.resize((192,208),Image.Resampling.NEAREST)


def main():
    OUT.mkdir(exist_ok=True)
    catalog = []
    preview = Image.new('RGB',(1060,548),'#050B18')
    d = ImageDraw.Draw(preview)
    font = ImageFont.load_default(size=21)
    for i,name in enumerate(NAMES):
        sheet = Image.new('RGBA',(1536,2288))
        for r,count in enumerate(ROWS):
            for c in range(count):
                cell = frame(i,r,c)
                box = cell.getbbox()
                assert box and min(box)>0 and box[2]<192 and box[3]<208,(i,r,c,box)
                sheet.paste(cell,(192*c,208*r))
        slug = name.lower()
        catalog.append(dict(id=slug,name=name,file=slug+'.png'))
        sheet.save(OUT/(slug+'.png'))
        x,y = 16+i%5*208,16+i//5*264
        d.rounded_rectangle((x,y,x+195,y+249),22,'#142039')
        f = frame(i,0,6)
        preview.paste(f,(x+2,y+4),f)
        d.text((x+98,y+222),name,font=font,anchor='mm',fill='#E5F8FF')
    preview.save(ROOT.parents[2]/'docs/pets.png')
    (OUT/'pets.json').write_text(json.dumps(catalog,indent=2)+'\n')


if __name__ == '__main__':
    main()
