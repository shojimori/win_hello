"""Python 3, standard library only. Coordinates in 32px design space."""
import json
from pathlib import Path
from struct import pack

# Each stroke is a chain of round segments: RGB, diameter, points.
STROKES = json.loads('''[
["fffaf0",5,[[10,10],[29,29]]],
["352438",4,[[10,10],[29,29]]],
["f29a52",2,[[10,10],[29,29]]],
["fff0a6",1,[[12,11.5],[26,25.5]]],
["352438",4,[[24,24],[29,29]]],
["37bab6",2,[[24,24],[29,29]]],
["fffaf0",5,[[11,10],[13,6],[18,3],[16,7],[11,10],[6,13],[3,18],[7,16],[11,10]]],
["352438",4,[[11,10],[13,6],[18,3],[16,7],[11,10],[6,13],[3,18],[7,16],[11,10]]],
["38c4bb",2,[[11,10],[13,6],[18,3],[16,7],[11,10],[6,13],[3,18],[7,16],[11,10]]],
["a4ffed",1,[[12,9],[15,6],[17,5]]],
["fffaf0",7,[[4,4],[8,5],[7,7],[5,8],[9,9]]],
["352438",6,[[4,4],[8,5],[7,7],[5,8],[9,9]]],
["fa6479",4,[[4,4],[8,5],[7,7],[5,8],[9,9]]],
["ffae99",2,[[4,4],[8,5]]],
["fff3cb",1,[[3,3],[10,10]]],
["352438",5,[[10,12],[12,10]]],
["ffc54c",3,[[10,12],[12,10]]],
["fff8d2",1,[[10,11],[11,10]]]
]''')


def pixel(x, y):
    for color, width, points in reversed(STROKES):
        for (a, b), (c, d) in zip(points, points[1:]):
            u, v = c - a, d - b
            t = min(1, max(0, ((x-a)*u + (y-b)*v) / (u*u + v*v)))
            if (x-a-u*t)**2 + (y-b-v*t)**2 <= (width/2)**2:
                return bytes.fromhex(color)


def bitmap(n):
    xor, mask = bytearray(), bytearray()
    for y in reversed(range(n)):
        bits = 0
        for x in range(n):
            samples = [pixel((8*x+i+.5)*4/n, (8*y+j+.5)*4/n)
                       for j in range(8) for i in range(8)]
            rgb = list(filter(None, samples))
            bits = bits*2 + int(not rgb)
            if rgb:
                xor.extend(sum(channel)//len(rgb) for channel in zip(*[p[::-1] for p in rgb]))
                xor.append((255*len(rgb)+32)//64)
            else:
                xor.extend(bytes(4))
        mask.extend((bits << (-n % 32)).to_bytes(4*((n+31)//32), 'big'))
    return pack('<IiiHHIIiiII', 40, n, n*2, 1, 32, 0, len(xor), 0, 0, 0, 0) + xor + mask


def generate():
    sizes = (32, 48)
    directory = bytearray(pack('<HHH', 0, 2, len(sizes)))
    data = bytearray()
    for n in sizes:
        frame = bitmap(n)
        tip = 10*n//32
        directory.extend(pack('<BBBBHHII', n, n, 0, 0, tip, tip, len(frame),
                              6 + 16*len(sizes) + len(data)))
        data.extend(frame)
    path = Path(__file__).resolve().parent / 'assets' / 'cat_teaser.cur'
    path.parent.mkdir(exist_ok=True)
    path.write_bytes(directory + data)


if __name__ == '__main__':
    generate()
