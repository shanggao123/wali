"""Convert generated Sharingan frames to the existing RGB565 eye-pack format."""
import json
import struct
import zlib
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
DEST = ROOT / 'assets' / 'sharingan'

def rgb565(image):
    raw = image.convert('RGB').tobytes()
    output = bytearray()
    for r, g, b in zip(raw[0::3], raw[1::3], raw[2::3]):
        output.extend(struct.pack('>H', ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)))
    return bytes(output)

def pack(pairs, path):
    assert 1 <= len(pairs) <= 20 and len({i for i, _, _ in pairs}) == len(pairs)
    payload = b''.join(bytes([i]) + left + right for i, left, right in pairs)
    header = struct.pack('<IHBBHHIIIII', 0x45594557, 2, len(pairs), 0, 240, 240,
                         115200, len(payload), 0, zlib.crc32(payload), 0)
    assert len(header) == 32
    assert len(payload) == len(pairs) * 230401
    path.write_bytes(header + payload)

def main():
    output = DEST / 'eyes_240'
    output.mkdir(parents=True, exist_ok=True)
    names = ['one_tomoe', 'two_tomoe', 'three_tomoe', 'mangekyo']
    pairs = []
    for index, name in enumerate(names, start=1):
        source = DEST / 'source' / f'stage_{index:02d}_{name}.png'
        with Image.open(source) as opened:
            assert opened.width == opened.height
            image = opened.convert('RGB').resize((240, 240), Image.Resampling.LANCZOS)
        image_id = index + 10
        for side in ['left', 'right']:
            image.save(output / f'pair_{image_id:02d}_{side}.png')
        pixels = rgb565(image)
        assert len(pixels) == 115200
        pairs.append((image_id, pixels, pixels))
    pack(pairs, DEST / 'sharingan-only.weye')
    originals = []
    for image_id in range(1, 11):
        sides = []
        for side in ['left', 'right']:
            path = ROOT / 'assets' / 'eyes_240_exact' / f'pair_{image_id:02d}_{side}.png'
            with Image.open(path) as image:
                assert image.size == (240, 240)
                sides.append(rgb565(image))
        originals.append((image_id, *sides))
    pack(originals + pairs, DEST / 'originals-and-sharingan.weye')
    (DEST / 'sequence.json').write_text(json.dumps({'ids':[11,12,13,14], 'interval_ms':600, 'loop':True}, indent=2), encoding='utf-8')
    print('PASS: eight 240x240 PNGs; four-pair and fourteen-pair CRC32 resource packs')

if __name__ == '__main__':
    main()
