"""Bake Grenville's 4 x 2 straight-alpha impact atlas using the standard library."""

import math
import random
import struct
import zlib
from pathlib import Path

TILE = 128
rng = random.Random(81723)
lattice = [[rng.random() for _ in range(128)] for _ in range(128)]


def saturate(x):
    return min(1, max(0, x))


def noise(x, y):
    i, j = math.floor(x), math.floor(y)
    u, v = x - i, y - j
    a, b = lattice[j % 128], lattice[(j + 1) % 128]
    return (1 - v) * ((1 - u) * a[i % 128] + u * a[(i + 1) % 128]) + v * (
        (1 - u) * b[i % 128] + u * b[(i + 1) % 128]
    )


def tile(index):
    # Thin radial cracks for chips, longer shrapnel trails for frag blasts.
    bullet = index < 3
    rays = []
    for _ in range(9 if bullet else 34):
        angle = rng.random() * math.tau
        rays.append((math.cos(angle), math.sin(angle), rng.uniform(.34, .88), rng.uniform(.009, .047)))
    data = bytearray()
    for j in range(TILE):
        for i in range(TILE):
            x, y = (2 * i + 1) / TILE - 1, (2 * j + 1) / TILE - 1
            r = math.hypot(x, y)
            if r >= .96:
                data.extend(bytes(4))
                continue
            # The last two tiles share the same fuel spill contour.
            u = x + 5.2 * min(index, 6)
            cloud = noise(u * 3.4, y * 3.4) - .5
            grit = noise(u * 13, y * 13) - .5
            grain = rng.random()
            d = r + .32 * cloud + .13 * grit + .05 * (grain - .5)
            rgb = (33, 24, 21)
            if bullet or index in (4, 5):
                trails = 0
                for a, b, length, width in rays:
                    t = (a * x + b * y) / length
                    if 0 < t < 1:
                        cross = abs(a * y - b * x + .04 * grit)
                        trails = max(trails, saturate(1 - cross / width) * (1 - t * t))
                if bullet:
                    hole = saturate((.185 - r - .055 * grit) * 48)
                    chip = saturate((.40 - d) * 8) * (.38 + .42 * grain)
                    alpha = max(hole, chip, trails)
                    rgb = (6, 4, 3) if hole > .3 else (61, 39, 29)
                else:
                    alpha = max(trails, saturate((.79 - d) * 1.9) * (.62 + .38 * grain))
            elif index == 3:
                # The smoke canister leaves only a dust smudge.
                rgb = (83, 88, 95)
                alpha = saturate((.77 - d) * 1.35) * (.44 + .36 * grain)
            else:
                edge = d + .38 * cloud + .13 * math.sin(8 * x + 2 * y)
                if index == 6:
                    alpha = saturate((.68 - edge) * 4) * (.63 + .37 * grain)
                else:
                    rgb = (255, 77, 9)
                    # Broken pockets of embers along the spill, with a few
                    # hot specks still glowing inside the charred wood.
                    heat = saturate(3.8 * (noise(u * 7, y * 7) - .38))
                    rim = saturate(1 - abs(.49 - edge) * 13) * heat * grain**2
                    alpha = max(rim, saturate((.52 - edge) * 5) * grain**28 * heat)
            data.extend((*rgb, round(255 * alpha * saturate((.95 - r) * 8))))
    return data


def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


def bake():
    tiles = [tile(i) for i in range(8)]
    rows = bytearray()
    for y in range(TILE * 2):
        rows.append(0)
        start = (y % TILE) * TILE * 4
        for x in range(4):
            rows.extend(tiles[4 * (y // TILE) + x][start:start + TILE * 4])
    header = struct.pack(">IIBBBBB", TILE * 4, TILE * 2, 8, 6, 0, 0, 0)
    result = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(rows, 9))
    (Path(__file__).resolve().parents[1] / "assets/impacts.png").write_bytes(result + chunk(b"IEND", b""))


if __name__ == "__main__":
    bake()
