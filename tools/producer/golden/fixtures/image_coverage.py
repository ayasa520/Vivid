"""Exercise opacity ramps and the channel layout of uncompressed image layers."""

import struct


def ramp(channels, nearest):
    width, height = 160, 135
    fmt = {1: 9, 2: 8, 4: 0}[channels]
    pixels = bytearray()
    for y in range(height):
        for x in range(width):
            opacity = round(255 * (x % 32) / 31)
            pixels.extend(((x * 3 + y) % 256, (x + y * 7) % 256, 183, opacity)[:channels])
    return (b"TEXV0005\0TEXI0001\0"
            + struct.pack("<7i", fmt, 3 if nearest else 2, width, height, width, height, 0)
            + b"TEXB0001\0" + struct.pack("<5i", 1, 1, width, height, len(pixels)) + pixels)


def make_fixture():
    columns = [
        ("stepped", "alphatocoverage", 1.0),
        ("linear", "alphatocoverage", 1.0),
        ("linear", "alphatocoverage", 0.65),
        ("linear", "translucent", 0.65),
        ("red", "normal", 1.0),
        ("rg", "normal", 1.0),
    ]
    layers = []
    for row, shader in enumerate(("genericimage2", "genericimage2", "genericimage3", "genericimage4")):
        for col, (texture, blend, opacity) in enumerate(columns):
            layers.append({
                "kind": "image", "shader": shader, "blending": blend, "texture_key": texture,
                "size": [320, 270], "origin": [160 + 320 * col, 945 - 270 * row, 0],
                "material": {"combos": {"version": 2}} if row == 1 else {},
                "alpha": opacity, "color": [0.55, 0.72, 0.85],
            })
    return {
        "description": "Four image paths compare coverage, opacity, and red and red-green textures.",
        "docs": ["scene/first/assets.md"],
        "general": {"clearcolor": "0.018 0.027 0.071"},
        "files": {
            "materials/stepped.tex": ramp(4, True),
            "materials/linear.tex": ramp(4, False),
            "materials/red.tex": ramp(1, True),
            "materials/rg.tex": ramp(2, True),
        },
        "layers": layers,
    }
