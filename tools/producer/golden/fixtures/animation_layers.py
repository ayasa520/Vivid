"""Check named puppet tracks and the scopes of their property timelines."""

import struct


def triangle():
    """Create a single weighted triangle, a bone and a looping translation clip."""
    def pack(fmt, *values):
        return struct.pack("<" + fmt, *values)

    def string(value):
        return value.encode("ascii") + b"\0"

    model = bytearray(string("MDLV0023") + pack("III", 0x01800009, 1, 1))
    model.extend(string("materials/marker.json"))
    vertices = bytearray()
    for x, y, u, v in ((-6, -5, 0, 1), (6, -5, 1, 1), (0, 6, 0.5, 0)):
        vertices.extend(pack("3f3f4f4I4f2f", x, y, 0, 0, 0, 1, 1, 0, 0, 1,
                             0, 0, 0, 0, 1, 0, 0, 0, u, v))
    model.extend(pack("I6fII", 0, 0, 0, 0, 0, 0, 0, 0x0180000F, len(vertices)))
    model.extend(vertices)
    model.extend(pack("I3HBBI", 6, 0, 1, 2, 0, 0, 0))

    def chunk(name, payload):
        model.extend(string(name))
        model.extend(pack("I", len(model) + 4 + len(payload)))
        model.extend(payload)

    identity = pack("16f", *(float(i % 5 == 0) for i in range(16)))
    bone = pack("HH", 1, 0) + string("Axis") + pack("IiI", 0, -1, 64) + identity + string("{}")
    bone += pack("HBIIB", 0, 0, 0, 0, 1) + pack("3f", 0, 0, 0) + identity + pack("BIBI", 1, 0, 1, 0)
    chunk("MDLS0004", bone)
    keys = b"".join(pack("9f", x, 0, 0, 0, 0, 0, 1, 1, 1) for x in (0, 1, 0))
    clip = pack("III", 1, 99, 0) + string("Slide") + string("loop")
    clip += pack("fIIIII", 12, 2, 0, 1, 0, len(keys)) + keys
    clip += pack("IBB6fBI", 0, 0, 0, -6, -5, 0, 7, 6, 0, 0, 0)
    chunk("MDLA0006", clip)
    model.append(0)
    return bytes(model)


SCRIPT = """'use strict';
let started = false;
export function update(value) {
    if (!started) {
        started = true;
        const first = thisLayer.getAnimationLayer(0);
        const last = thisLayer.getAnimationLayer('Repeat');
        if (first.name !== 'Repeat' || first.rate !== 1 || last.rate !== 0.5 ||
            thisLayer.getAnimationLayer(2).name !== '') throw new Error('layer identity');
        for (const key of ['Slide', '0', '', -1, 3, 0.5, true, NaN, null, undefined]) {
            if (thisLayer.getAnimationLayer(key) !== null) throw new Error('index ' + key);
        }
        if (thisLayer.getAnimationLayer() !== null || thisLayer.getAnimation('Shift') !== null ||
            first.getAnimation() !== null || first.getAnimation('shift') !== null ||
            last.getAnimation('blend').name !== 'Shift') throw new Error('timeline scope');
        thisScene.getAnimation('Shift').play();
        if (!first.getAnimation('blend').isPlaying() || last.getAnimation('Shift').isPlaying())
            throw new Error('scene lookup');
        last.getAnimation('Shift').play();
        if (!last.getAnimation('blend').isPlaying()) throw new Error('layer lookup');
    }
    return value;
}
"""


def make_fixture():
    def track(index, rate, end):
        return {
            "id": 100 + index,
            "animation": 99,
            "name": "Repeat",
            "visible": True,
            "additive": False,
            "rate": rate,
            "blend": {
                "value": 0.125,
                "animation": {
                    "options": {"fps": 30, "length": 16, "mode": "single",
                                "name": "Shift", "startpaused": True},
                    "c0": [{"frame": 0, "value": 0.125}, {"frame": 15, "value": end}],
                },
            },
        }

    return {
        "description": "A moving triangle shares a clip across named tracks with overlapping aliases.",
        "texture_assets": {"marker": {"kind": "checker", "size": [32, 32]}},
        "files": {
            "models/triangle.mdl": triangle(),
            "models/triangle.json": {"width": 12, "height": 12, "autosize": False,
                                     "material": "materials/marker.json", "puppet": "models/triangle.mdl"},
            "materials/marker.json": {"passes": [
                {"shader": "genericimage2", "textures": ["marker"], "blending": "translucent",
                 "combos": {"version": 2}, "cullmode": "nocull",
                 "depthtest": "disabled", "depthwrite": "disabled"}
            ]},
        },
        "objects": [{
            "id": 10, "name": "marker", "image": "models/triangle.json", "size": "12 12",
            "origin": "960 540 0", "scale": "48 48 1", "angles": "0 0 0",
            "color": "1 1 1", "alpha": 1, "parallaxDepth": "0 0",
            "visible": {"value": True, "script": SCRIPT},
            "animationlayers": [
                track(0, 1, 0.5), track(1, 0.5, 0.25),
                {"id": 102, "animation": 99, "visible": False, "blend": 0, "rate": 1},
            ],
        }],
    }
