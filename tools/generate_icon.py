#!/usr/bin/env python3
"""Render assets/edgeglow.svg into a classic multi-resolution ICO using only the stdlib.

The SVG is a fixed set of simple shapes (rounded rects, a circle and one cubic
bezier), so no external SVG rasterizer is required. Each icon layer is rendered
with supersampling and written as a 32-bpp BMP DIB, which every Windows version
accepts.
"""

import math
import os
import struct

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SVG_PATH = os.path.join(ROOT, "assets", "edgeglow.svg")
ICO_PATH = os.path.join(ROOT, "assets", "edgeglow.ico")
SIZES = (16, 24, 32, 48, 256)

BG_STOPS = ((0.0, (34, 37, 44)), (1.0, (17, 19, 23)))
BORDER_STOPS = ((0.0, (255, 94, 94)), (0.5, (235, 45, 45)), (1.0, (184, 29, 29)))
FOREGROUND = (243, 244, 246)
AMBIENT_COLOR = (235, 45, 45)
AMBIENT_RADIUS = 0.65 * 212.0

BEZIER = ((80.0, 168.0), (80.0, 138.0), (176.0, 138.0), (176.0, 168.0))
BEZIER_SEGMENTS = 64


def clamp01(value):
    return 0.0 if value < 0.0 else (1.0 if value > 1.0 else value)


def rounded_rect_sdf(x, y, cx, cy, half, radius):
    qx = abs(x - cx) - (half - radius)
    qy = abs(y - cy) - (half - radius)
    return (math.hypot(max(qx, 0.0), max(qy, 0.0))
            + min(max(qx, qy), 0.0) - radius)


def sample_gradient(stops, t):
    t = clamp01(t)
    if t <= stops[0][0]:
        return stops[0][1]
    for (p0, c0), (p1, c1) in zip(stops, stops[1:]):
        if t <= p1:
            k = (t - p0) / (p1 - p0)
            return tuple(c0[i] + (c1[i] - c0[i]) * k for i in range(3))
    return stops[-1][1]


def bezier_point(t):
    u = 1.0 - t
    a, b, c, d = BEZIER
    return (a[0] * u**3 + 3 * b[0] * u * u * t + 3 * c[0] * u * t * t + d[0] * t**3,
            a[1] * u**3 + 3 * b[1] * u * u * t + 3 * c[1] * u * t * t + d[1] * t**3)


SEGMENTS = tuple((bezier_point(i / BEZIER_SEGMENTS),
                  bezier_point((i + 1) / BEZIER_SEGMENTS))
                 for i in range(BEZIER_SEGMENTS))


def point_segment_distance_squared(px, py, ax, ay, bx, by):
    vx, vy = bx - ax, by - ay
    wx, wy = px - ax, py - ay
    length_squared = vx * vx + vy * vy
    t = clamp01((wx * vx + wy * vy) / length_squared) if length_squared > 0 else 0.0
    dx, dy = wx - t * vx, wy - t * vy
    return dx * dx + dy * dy


def render_layer(size, supersample):
    grid = size * supersample
    scale = 256.0 / grid
    accum = [0.0] * (grid * grid * 4)

    for j in range(grid):
        y = (j + 0.5) * scale
        row = j * grid
        for i in range(grid):
            x = (i + 0.5) * scale
            # r/g/b are kept premultiplied; a is the coverage.
            r = g = b = a = 0.0

            if rounded_rect_sdf(x, y, 128.0, 128.0, 112.0, 52.0) <= 0.0:
                cr, cg, cb = sample_gradient(BG_STOPS, ((x - 16.0) + (y - 16.0)) / 448.0)
                r, g, b, a = cr, cg, cb, 1.0

            if rounded_rect_sdf(x, y, 128.0, 128.0, 106.0, 46.0) <= 0.0:
                distance = math.hypot(x - 128.0, y - 128.0) / AMBIENT_RADIUS
                alpha = 0.32 * clamp01((distance - 0.65) / 0.35)
                if alpha > 0.0:
                    cr, cg, cb = AMBIENT_COLOR
                    r = cr * alpha + r * (1.0 - alpha)
                    g = cg * alpha + g * (1.0 - alpha)
                    b = cb * alpha + b * (1.0 - alpha)
                    a = alpha + a * (1.0 - alpha)

            distance = rounded_rect_sdf(x, y, 128.0, 128.0, 104.0, 44.0)
            if -14.0 <= distance <= 0.0:
                cr, cg, cb = sample_gradient(BORDER_STOPS, ((x - 24.0) + (y - 24.0)) / 416.0)
                r, g, b, a = cr, cg, cb, 1.0

            if (x - 128.0) ** 2 + (y - 100.0) ** 2 <= 22.0 ** 2:
                cr, cg, cb = FOREGROUND
                r, g, b, a = cr, cg, cb, 1.0

            if 71.0 <= x <= 185.0 and 129.0 <= y <= 177.0:
                for (ax, ay), (bx, by) in SEGMENTS:
                    if point_segment_distance_squared(x, y, ax, ay, bx, by) <= 81.0:
                        cr, cg, cb = FOREGROUND
                        r, g, b, a = cr, cg, cb, 1.0
                        break

            index = (row + i) * 4
            accum[index] = r
            accum[index + 1] = g
            accum[index + 2] = b
            accum[index + 3] = a

    pixels = bytearray(size * size * 4)
    inverse_area = 1.0 / (supersample * supersample)
    for y in range(size):
        for x in range(size):
            sr = sg = sb = sa = 0.0
            for dy in range(supersample):
                row = (y * supersample + dy) * grid
                for dx in range(supersample):
                    index = (row + x * supersample + dx) * 4
                    sr += accum[index]
                    sg += accum[index + 1]
                    sb += accum[index + 2]
                    sa += accum[index + 3]
            alpha = sa * inverse_area
            if alpha > 0.0:
                rr = min(255, int(sr / sa + 0.5))
                gg = min(255, int(sg / sa + 0.5))
                bb = min(255, int(sb / sa + 0.5))
            else:
                rr = gg = bb = 0
            index = (y * size + x) * 4
            pixels[index] = rr
            pixels[index + 1] = gg
            pixels[index + 2] = bb
            pixels[index + 3] = int(alpha * 255.0 + 0.5)
    return bytes(pixels)


def make_dib(size, pixels):
    header = struct.pack("<IiiHHIIiiII", 40, size, size * 2, 1, 32,
                         0, 0, 0, 0, 0, 0)
    xor = bytearray()
    for y in range(size - 1, -1, -1):
        for x in range(size):
            index = (y * size + x) * 4
            r, g, b, a = pixels[index], pixels[index + 1], pixels[index + 2], pixels[index + 3]
            xor.extend((b, g, r, a))
    and_mask = bytes(((size + 31) // 32) * 4 * size)
    return header + bytes(xor) + and_mask


def write_ico(layers, path):
    count = len(layers)
    offset = 6 + 16 * count
    entries = []
    payload = bytearray()
    for size, pixels in layers:
        dib = make_dib(size, pixels)
        encoded_size = 0 if size == 256 else size
        entries.append(struct.pack("<BBBBHHII", encoded_size, encoded_size,
                                   0, 0, 1, 32, len(dib), offset))
        payload.extend(dib)
        offset += len(dib)
    with open(path, "wb") as stream:
        stream.write(struct.pack("<HHH", 0, 1, count))
        stream.write(b"".join(entries))
        stream.write(payload)


def main():
    if not os.path.isfile(SVG_PATH):
        raise SystemExit("missing source SVG: " + SVG_PATH)
    layers = []
    for size in SIZES:
        supersample = 2 if size == 256 else 4
        layers.append((size, render_layer(size, supersample)))
        print("rendered {}x{}".format(size, size))
    write_ico(layers, ICO_PATH)
    print("wrote " + ICO_PATH)


if __name__ == "__main__":
    main()
