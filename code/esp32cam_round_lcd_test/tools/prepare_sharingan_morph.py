"""Build morph fields from attributed Naruto reference diagrams, not AI art."""
from pathlib import Path
import math
import statistics
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
SIZE = 240

def distance(mask, seed):
    data = [0.0 if value == seed else 1000.0 for value in mask]
    for order, neighbours in [(range(SIZE), [(-1, 0, 1), (0, -1, 1), (-1, -1, 1.4142), (1, -1, 1.4142)]),
                              (range(SIZE-1, -1, -1), [(1, 0, 1), (0, 1, 1), (1, 1, 1.4142), (-1, 1, 1.4142)])]:
        for y in order:
            for x in order:
                i = y*SIZE+x
                for dx, dy, weight in neighbours:
                    nx, ny = x+dx, y+dy
                    if 0 <= nx < SIZE and 0 <= ny < SIZE:
                        data[i] = min(data[i], data[ny*SIZE+nx]+weight)
    return data

def main():
    output = ROOT/'main/assets'
    fields = bytearray()
    background = bytearray()
    for stage in range(11, 18):
        image = Image.open(ROOT/f'assets/sharingan/canon/stage_{stage}.png').convert('RGB')
        pixels = list(image.getdata())
        mask = []
        for i, (r,g,b) in enumerate(pixels):
            radius = math.hypot(i%SIZE-119.5, i//SIZE-119.5)
            mask.append(radius < 101 and r < 90)
        outside = distance(mask, True)
        inside = distance(mask, False)
        for out, inn in zip(outside, inside):
            value = max(-127,min(127,round((out-inn)*2)))
            fields.append(value & 255)
        if stage == 11:
            reds = [p for i,p in enumerate(pixels) if p[0]>120 and math.hypot(i%SIZE-119.5,i//SIZE-119.5)<90]
            red = tuple(int(statistics.median(p[c] for p in reds)) for c in range(3))
            for i,p in enumerate(pixels):
                if math.hypot(i%SIZE-119.5,i//SIZE-119.5)<101:
                    p=red
                r,g,b=p
                value=((r>>3)<<11)|((g>>2)<<5)|(b>>3)
                background.extend(value.to_bytes(2,'big'))
    assert len(fields)==7*SIZE*SIZE and len(background)==SIZE*SIZE*2
    (output/'sharingan_fields.bin').write_bytes(fields)
    (output/'sharingan_background.bin').write_bytes(background)
    print('PASS: seven signed motif fields and a stationary iris background')

if __name__=='__main__': main()
