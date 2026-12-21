"""Independent logical RGB oracle for the desktop and browser players."""
from pathlib import Path
import subprocess
import sys
import tempfile
from fractions import Fraction
from math import floor

W, H = 320, 180


def samples(a, b, rows=False):
    """Integer lattice coordinates, half ties toward positive infinity."""
    dx, dy = b[0] - a[0], b[1] - a[1]
    n = abs(dy) if rows else max(abs(dx), abs(dy))
    return [(a[0] + floor(Fraction(i * dx, n or 1) + Fraction(1, 2)),
             a[1] + floor(Fraction(i * dy, n or 1) + Fraction(1, 2)))
            for i in range(n + (not rows))]


def fixture():
    pixels = bytearray(W * H * 3)
    nodes = ['(clear "#000")']

    def stamp(x, y, width=1, rgb=b'\xff\xff\xff'):
        for j in range(y, y + width):
            for i in range(x, x + width):
                if 0 <= i < W and 0 <= j < H:
                    k = 3 * (j * W + i)
                    pixels[k:k+3] = rgb

    def stroke(a, b):
        nodes.append(f'(line :grid 1 :x1 {a[0]} :y1 {a[1]} :x2 {b[0]} :y2 {b[1]})')
        for p in samples(a, b):
            stamp(*p)

    for x in (-24, 24):
        for y in (-7, 7):
            for dx, dy in ((x, y), (y, x)):
                stroke((40, 40), (40 + dx, 40 + dy))
                stroke((110 + dx, 40 + dy), (110, 40))
    stroke((-10, -2), (60, 7))
    stroke((319, 179), (324, 183))
    # Overlapping stamps force submission beyond the 256-span scratch array.
    nodes.append('(line :grid 1 :width 2 :x1 0 :y1 170 :x2 319 :y2 170)')
    for x in range(W):
        stamp(x, 170, 2)
    stroke((318, 0), (318, 179))
    stroke((0, 0), (65535, 32767))
    stroke((0, 0), (319, 179))
    stroke((-1073741824, 17), (-1073741823, 18))
    nodes.append('(transform :x 240 :y 30 (line :grid 1 :from [-2.5 0.5] :angle 0 :length 4))')
    for x in range(238, 243):
        stamp(x, 31)
    stroke((170, 20), (170, 20))
    nodes.append('(transform :x 200 :y 30 :rotation 90 (line :grid 1 :x1 0 :y1 0 :x2 20 :y2 4 :width 3))')
    for x, y in samples((0, 0), (20, 4)):
        stamp(200 - y, 30 + x, 3)
    nodes.append('(camera :zoom 2 (color-filter :tint "#f00" (line :grid 0.5 :x1 -0.5 :y1 40 :x2 32 :y2 44.5)))')
    for p in samples((-1, 80), (64, 89)):
        stamp(*p, 2, b'\xff\0\0')
    # A row-stepped body and an offset highlight stay independent rectangles.
    for offset, color in [(0, '884422'), (1, 'ffcc88')]:
        for x, y in samples((40, 120), (80, 130), rows=True):
            nodes.append(f'(rect :x {x+offset} :y {y} :w 1 :h 1 :color "#{color}")')
            stamp(x + offset, y, 1, bytes.fromhex(color))
    return '(group ' + '\n'.join(nodes) + ')', bytes(pixels)


def scenes():
    body, expected = fixture()
    yield f"""(game grid :title "Grid" :size [320 180] :initial 0 :update advance :view draw)
(defn advance [dt n] n)
(defn draw [n] (group {body} (capture-boundary)))""", expected
    root = Path(__file__).resolve().parents[1]
    dense = bytearray(W * H * 3)
    for i in range(32):
        for x, y in samples((0, 0), (63, 17)):
            k = 3 * ((y + 22 * (i // 4)) * W + x + 80 * (i % 4))
            dense[k:k+3] = bytes([255] * 3)
    for path in ('tests/benchmarks/scenarios/grid-rects.glyph', 'examples/grid-lines/game.glyph'):
        yield (root / path).read_text().rstrip()[:-2] + ' (capture-boundary)))', bytes(dense)


if __name__ == '__main__':
    a, b = (0, 0), (4, 2)
    assert samples(a, b) == [(0, 0), (1, 1), (2, 1), (3, 2), (4, 2)]
    assert samples(b, a) == samples(a, b)[::-1]
    assert samples(a, b, rows=True) == [(0, 0), (2, 1)]
    assert samples(a, a) == [a] and not samples(a, a, rows=True)
    with tempfile.TemporaryDirectory() as work:
        game = Path(work) / 'game.glyph'
        reference = Path(work) / 'expected.rgb'
        for scene, pixels in scenes():
            game.write_text(scene)
            reference.write_bytes(pixels)
            subprocess.run([sys.argv[1], '--grid', sys.argv[2], game, reference], check=True)
