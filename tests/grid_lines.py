"""Independent logical RGB oracle for the desktop and browser players."""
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


if __name__ == '__main__':
    a, b = (0, 0), (4, 2)
    assert samples(a, b) == [(0, 0), (1, 1), (2, 1), (3, 2), (4, 2)]
    assert samples(b, a) == samples(a, b)[::-1]
    assert samples(a, b, rows=True) == [(0, 0), (2, 1)]
    assert samples(a, a) == [a] and not samples(a, a, rows=True)
    fixture()
