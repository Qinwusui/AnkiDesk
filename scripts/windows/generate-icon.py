#!/usr/bin/env python3
"""Generate the shared teal rounded A artwork. Python standard library only."""
import struct
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TEAL = (15, 118, 110, 255)
WHITE = (255, 255, 255, 255)
# Coordinates use the original 32px tray canvas; paths avoid platform-dependent fonts.
A = [(7.5, 25), (13.5, 7), (18.5, 7), (24.5, 25), (20, 25), (18.8, 21), (13.2, 21), (12, 25)]
HOLE = [(14.2, 17.5), (17.8, 17.5), (16, 11.5)]


def inside(x, y, polygon):
    hit = False
    for (ax, ay), (bx, by) in zip(polygon, polygon[1:] + polygon[:1]):
        if (ay > y) != (by > y) and x < (bx - ax) * (y - ay) / (by - ay) + ax:
            hit = not hit
    return hit


def png(size):
    rows = bytearray()
    for y in range(size):
        rows.append(0)
        for x in range(size):
            samples = []
            for sy in range(4):
                for sx in range(4):
                    px, py = (x + (sx + .5) / 4) * 32 / size, (y + (sy + .5) / 4) * 32 / size
                    dx, dy = max(4.5 - px, 0, px - 27.5), max(4.5 - py, 0, py - 27.5)
                    color = (0, 0, 0, 0) if dx * dx + dy * dy > 4.5 * 4.5 else TEAL
                    if color[3] and inside(px, py, A) and not inside(px, py, HOLE):
                        color = WHITE
                    samples.append(color)
            rows.extend(round(sum(c[i] for c in samples) / 16) for i in range(4))
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', size, size, 8, 6, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(rows, 9)) + chunk(b'IEND', b'')


sizes = [16, 24, 32, 48, 64, 128, 256]
images = [png(s) for s in sizes]
resource = ROOT / 'native/assets/ankidesk.png'
resource.parent.mkdir(parents=True, exist_ok=True)
resource.write_bytes(images[-1])
offset = 6 + 16 * len(sizes)
entries = []
for size, data in zip(sizes, images):
    entries.append(struct.pack('<BBBBHHII', size % 256, size % 256, 0, 0, 1, 32, len(data), offset))
    offset += len(data)
(ROOT / 'scripts/windows/AnkiDesk.ico').write_bytes(struct.pack('<HHH', 0, 1, len(sizes)) + b''.join(entries) + b''.join(images))
