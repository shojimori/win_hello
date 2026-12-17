"""python gen_sprites.py [mike chatora ...]   (Python 3 + Pillow)"""
from pathlib import Path
import sys
from PIL import Image, ImageDraw

# base, marking, bib, pattern, eye
coats = {
    "mike": ("fff8e8","f3a048","fff8e8","calico","392731"),
    "chatora": ("ffbc64","ca652e","fff2d5","stripe","392731"),
    "shiro": ("fffdfa","dfdfea","fffdfa","plain","355369"),
    "kuro": ("393646","272333","494555","plain","ffda77"),
    "sabatora": ("a6b3c2","52586b","faf6eb","stripe","302738"),
    "hachiware": ("414052","302e40","fffbeb","split","ffcf66"),
    "sabi": ("56404a","d97936","eaa45d","tortie","ffd877"),
    "gray": ("9995a9","757086","bdb9cc","plain","342938")
}
poses = ["sit","walk1","walk2","bored","sleep"]
S = 4
ink = "302331"
pink = "ff989c"

def oval(x,y,w,h,c):
    draw.ellipse(tuple(round(n*S) for n in (x-w,y-h,x+w,y+h)),fill="#"+c)

def blob(x,y,w,h,c):
    oval(x,y,w+1.6,h+1.6,ink)
    oval(x,y,w-1.6,h-1.6,c)

def line(c,r,*coords):
    points = [(round(x*S),round(y*S)) for x,y in zip(coords[::2],coords[1::2])]
    draw.line(points,fill="#"+c,width=round(2*r*S))
    for x,y in zip(coords[::2],coords[1::2]):
        oval(x,y,r,r,c)

def tri(c,*coords):
    draw.polygon([round(n*S) for n in coords],fill="#"+c)

def paint(base,mark,bib,pattern,eye,pose):
    x = 61
    y = 59
    step = 0
    if pose == "walk1" or pose == "walk2":
        x = 81
        y = 70
        step = 6
        if pose == "walk2":
            step = -6
            y = 66
        line(ink,8,36,87,22,80,13,65,14,50,21,42)
        line(base,5,36,87,22,80,13,65,14,50,21,42)
        line(mark,5,14,50,21,42)
        blob(43+step,104,8,9,base)
        blob(77+step,104,8,9,base)
        blob(56,88,36,21,base)
        oval(60,98,21,8,bib)
        oval(37,81,10,8,mark)
        blob(41-step,105,8,11,bib)
        blob(75-step,105,8,11,bib)
    elif pose == "sleep":
        x = 44
        y = 86
        blob(77,87,40,27,base)
        oval(88,74,14,9,mark)
        line(ink,10,111,88,107,99,95,106,77,108,64,106)
        line(base,7,111,88,107,99,95,106,77,108,64,106)
        line(mark,7,77,108,64,106)
        blob(43,110,14,6,bib)
    else:
        line(ink,9,82,106,99,104,110,95,112,83,108,75)
        line(base,6,82,106,99,104,110,95,112,83,108,75)
        line(mark,6,112,83,108,75)
        blob(61,91,29,22,base)
        oval(61,95,18,15,bib)
        blob(39,105,10,11,base)
        blob(83,105,10,11,base)
        blob(54,107,7,9,bib)
        blob(68,107,7,9,bib)
        if pose == "bored":
            y = 55
    # Rounded ears
    line(ink,4,x-31,y-8,x-28,y-35,x-8,y-20)
    line(ink,4,x+31,y-8,x+28,y-35,x+8,y-20)
    tri(base,x-31,y-8,x-28,y-36,x-6,y-18)
    tri(base,x+31,y-8,x+28,y-36,x+6,y-18)
    tri(pink,x-29,y-12,x-26,y-30,x-12,y-17)
    tri(pink,x+29,y-12,x+26,y-30,x+12,y-17)
    blob(x,y,36,26,base)
    if pattern == "calico" or pattern == "tortie":
        oval(x-14,y-13,13,9,mark)
        oval(x-21,y-6,11,10,mark)
        oval(x+17,y-10,13,10,"403642")
        if pattern == "tortie":
            oval(x+23,y+10,7,5,mark)
            oval(x+6,y-19,5,4,mark)
    elif pattern == "stripe":
        line(mark,2.5,x,y-21,x,y-12)
        line(mark,2.5,x-11,y-19,x-9,y-13)
        line(mark,2.5,x+11,y-19,x+9,y-13)
        line(mark,2,x-31,y,x-26,y+2)
        line(mark,2,x+31,y,x+26,y+2)
    elif pattern == "split":
        tri(bib,x,y-15,x-17,y+12,x+17,y+12)
        oval(x,y+13,21,9,bib)
    oval(x-5,y+8,9,7,bib)
    oval(x+5,y+8,9,7,bib)
    oval(x-23,y+8,5,2.6,pink)
    oval(x+23,y+8,5,2.6,pink)
    if pose == "sleep" or pose == "bored":
        lid = ink
        if base == "393646" or base == "56404a":
            lid = "ffe8ba"
        line(lid,1.7,x-20,y-1,x-15,y+2,x-10,y-1)
        line(lid,1.7,x+20,y-1,x+15,y+2,x+10,y-1)
    else:
        oval(x-15,y,5,6,eye)
        oval(x+15,y,5,6,eye)
        oval(x-16,y-2,1.9,1.9,"ffffff")
        oval(x+14,y-2,1.9,1.9,"ffffff")
    line(ink,1,x-29,y+5,x-40,y+3)
    line(ink,1,x-29,y+9,x-39,y+12)
    line(ink,1,x+29,y+5,x+40,y+3)
    line(ink,1,x+29,y+9,x+39,y+12)
    if pose == "bored":
        oval(x,y+12,7,9,ink)
        oval(x,y+16,5,3,pink)
        blob(78,83,10,12,bib)
        oval(78,86,5,4,pink)
        oval(73,81,1.6,2,pink)
        oval(78,79,1.6,2,pink)
        oval(83,81,1.6,2,pink)
    else:
        line(ink,1.2,x,y+6,x-3,y+10,x-6,y+9)
        line(ink,1.2,x,y+6,x+3,y+10,x+6,y+9)
    oval(x,y+4,3.2,2.1,"b95e65")

if __name__ == "__main__":
    for key in sys.argv[1:] or coats:
        directory = Path(__file__).resolve().parent / "sprites" / key
        palette = coats[key]
        directory.mkdir(parents=True, exist_ok=True)
        for name in poses:
            image = Image.new("RGBA", (128*S,128*S))
            draw = ImageDraw.Draw(image)
            paint(*palette,name)
            image.resize((128,128),Image.Resampling.BOX).save(directory / (name+".png"))
