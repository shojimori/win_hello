"""Run with Python 3.9+ and Pillow. No Node dependency."""
import json
from pathlib import Path
import struct
from PIL import Image, ImageDraw

root = Path(__file__).resolve().parent
art = json.loads((root / "art.json").read_text())
sizes = (32, 48)


def render(layers, size, palette=()):
    canvas = Image.new("RGBA", (768, 768))
    draw = ImageDraw.Draw(canvas)
    for color, *coords in layers:
        fill = palette[color] if isinstance(color, int) else color
        if len(coords) == 4:
            x, y, w, h = coords
            draw.ellipse((round(8*(x-w)), round(8*(y-h)),
                          round(8*(x+w))-1, round(8*(y+h))-1), fill)
        else:
            draw.polygon([round(v*8) for v in coords], fill)
    return canvas.resize((size, size), Image.Resampling.BOX)


def dib(n):
    image = render(art["bone"], n).transpose(Image.Transpose.FLIP_TOP_BOTTOM)
    pixels = image.tobytes("raw", "BGRA")
    stride = ((n+31)//32)*4
    mask = bytearray(n*stride)
    for i, alpha in enumerate(pixels[3::4]):
        if alpha == 0:
            y, x = divmod(i, n)
            mask[y*stride+x//8] |= 128 >> (x%8)
    return struct.pack("<IiiHH6I", 40, n, n*2, 1, 32, 0, len(pixels), 0, 0, 0, 0) + pixels + mask


def generate():
    for name, palette in art["palettes"].items():
        directory = root / "sprites" / "dog" / name
        directory.mkdir(parents=True, exist_ok=True)
        for pose, layers in art["poses"].items():
            render(layers, 96, palette).save(directory / (pose + ".png"))
    header = struct.pack("<HHH", 0, 2, len(sizes))
    data = b""
    for n in sizes:
        block = dib(n)
        header += struct.pack("<BBBBHHII", n, n, 0, 0, n//8, n//8,
                              len(block), 6+16*len(sizes)+len(data))
        data += block
    (root / "bone.cur").write_bytes(header + data)


if __name__ == "__main__":
    generate()
