"""A moving depth edge tests per-draw visibility of foreground and distant sprites."""

import math
import struct


def unit_quad():
    """One static mesh with a position and a UV pair at each corner."""
    corners = [(-0.5, -0.5), (0.5, -0.5), (0.5, 0.5), (-0.5, 0.5)]
    vertices = b"".join(struct.pack("<5f", x, y, 0, x + 0.5, y + 0.5) for x, y in corners)
    indices = struct.pack("<6H", 0, 1, 2, 0, 2, 3)
    return b"".join([
        b"MDLV0026\0", struct.pack("<III", 9, 1, 1), b"materials/wall.json\0",
        struct.pack("<I6fII", 0, -0.5, -0.5, 0, 0.5, 0.5, 0, 9, len(vertices)),
        vertices, struct.pack("<I", len(indices)), indices, bytes(15),
    ])


def make_fixture():
    files = {
        "models/wall.mdl": unit_quad(),
        "materials/wall.json": {"passes": [{
            "shader": "visibility", "textures": [], "blending": "normal",
            "cullmode": "nocull", "depthtest": "enabled", "depthwrite": "enabled",
        }]},
        "shaders/visibility.vert": """
attribute vec3 a_Position;
uniform mat4 g_ModelMatrix;
uniform mat4 g_ViewProjectionMatrix;
void main() {
    vec4 world = mul(vec4(a_Position, 1.0), g_ModelMatrix);
    gl_Position = mul(world, g_ViewProjectionMatrix);
}
""",
        "shaders/visibility.frag": "void main() { gl_FragColor = vec4(0.0, 0.0, 0.5, 1.0); }",
    }
    # Place the wall edge in pixel units at 960 x 540. Every material sees
    # identical geometry, so the opaque row isolates tint from opacity.
    focal = 270.0 / math.tan(math.radians(25))

    def position(x, y, depth, distant=False):
        z = depth if distant else depth - 4
        return f"{(480 - x) * depth / focal:.12f} {(270 - y) * depth / focal:.12f} {z}"

    walls = []
    cards = []
    for row, mode in enumerate(("additive", "normal", "translucent")):
        material = f"materials/{mode}.json"
        files[material] = {"passes": [{
            "shader": "billboard4", "combos": {"SPRITE": 1, "LIGHTING": 0, "FOG": 0},
            "textures": ["util/white"], "constantshadervalues": {"color": "1 0.5 0.25"},
            "blending": mode, "cullmode": "nocull", "depthtest": "disabled",
            "depthwrite": "disabled",
        }]}
        for col, (depth, edge) in enumerate(((2, -5), (2, -2), (2, 0), (8, 5), (8, 5), (2, 0))):
            index = 1 + 6 * row + col
            x, y = 80 + 160 * col, 90 + 180 * row
            distant = col == 4
            cards.append({
                "id": index, "name": f"{mode}-{col}", "sprite": material, "visible": True,
                "origin": position(x, y, 4, distant), "scale": "0.7 0.7 1",
                "occlusiontestscale": 0.83, "camerarelative": distant,
            })
            origin = position(x + edge - 15, y, depth)
            if col == 5:
                # A one-frame shift reverses the expected state in this column.
                start = float(origin.split()[0])
                shift = 6 * depth / focal
                origin = {"value": origin, "script": f"""'use strict';
let frame = 0;
export function update(v) {{
    v.x = {start} + (frame++ % 2 ? {shift} : -{shift});
    return v;
}}
"""}
            size = 30 * depth / focal
            walls.append({
                "id": 100 + index, "name": f"wall-{index}", "model": "models/wall.mdl",
                "origin": origin, "visible": True, "scale": f"{size} {size} 1",
                "castshadow": False, "reflected": False,
            })
    return {
        "description": "Three blend modes share partial depth occlusion. The last column moves every frame.",
        "docs": ["scene/models/camera.md"],
        "camera": {"center": "0 0 0", "eye": "0 0 -4", "up": "0 1 0"},
        "general": {"orthogonalprojection": None, "clearcolor": "0 0 0", "farz": 10000},
        "files": files, "objects": walls + cards,
    }
