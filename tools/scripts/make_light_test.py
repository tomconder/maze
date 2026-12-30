"""Writes the glTF binary used by assets/scenes/gltfspot.yaml.

A small marker box at the origin (a model needs a mesh) and three
KHR_lights_punctual lights, left to right:
  spot_down    a spot light that points straight down, with a soft edge.
  point_range  a point light with a range of 5, so its pool ends sharply.
  spot_angled  a spot light that points down and toward +Z.

Standard library only, and the output is the same on every run.

Usage: python tools/scripts/make_light_test.py <output.glb>
"""

import json
import math
import struct
import sys

from make_world_data_test import box, pad

# Rotations of the node, as quaternions (x, y, z, w). A spot light shines
# along its local -Z axis.
DOWN = (-math.sin(math.pi / 4), 0.0, 0.0, math.cos(math.pi / 4))
DOWN_AND_TOWARD_CAMERA = (-math.sin(3 * math.pi / 8), 0.0, 0.0,
                          math.cos(3 * math.pi / 8))


def main():
    positions, normals, indices = box((-0.2, 0, -0.2), (0.2, 0.4, 0.2))
    binary = b"".join(struct.pack("<3f", *p) for p in positions)
    binary += b"".join(struct.pack("<3f", *n) for n in normals)
    binary += b"".join(struct.pack("<I", i) for i in indices)
    count = len(positions)
    gltf = {
        "asset": {"version": "2.0",
                  "generator": "tools/scripts/make_light_test.py"},
        "extensionsUsed": ["KHR_lights_punctual"],
        "extensionsRequired": ["KHR_lights_punctual"],
        "extensions": {"KHR_lights_punctual": {"lights": [
            {"type": "spot", "name": "spot_down", "intensity": 1500,
             "spot": {"innerConeAngle": 0.15, "outerConeAngle": 0.45}},
            {"type": "point", "name": "point_range", "intensity": 600,
             "color": [0.6, 0.8, 1.0], "range": 5},
            {"type": "spot", "name": "spot_angled", "intensity": 1500,
             "color": [1.0, 0.7, 0.4],
             "spot": {"innerConeAngle": 0.15, "outerConeAngle": 0.45}},
        ]}},
        "scene": 0,
        "scenes": [{"nodes": [0, 1, 2, 3]}],
        "nodes": [
            {"name": "marker", "mesh": 0},
            {"name": "spot_down", "translation": [-6, 4, 0],
             "rotation": list(DOWN),
             "extensions": {"KHR_lights_punctual": {"light": 0}}},
            {"name": "point_range", "translation": [0, 2.5, 0],
             "extensions": {"KHR_lights_punctual": {"light": 1}}},
            {"name": "spot_angled", "translation": [6, 4, -4],
             "rotation": list(DOWN_AND_TOWARD_CAMERA),
             "extensions": {"KHR_lights_punctual": {"light": 2}}},
        ],
        "materials": [{"name": "marker", "pbrMetallicRoughness": {
            "baseColorFactor": [0.8, 0.8, 0.8, 1.0],
            "metallicFactor": 0.0, "roughnessFactor": 0.8}}],
        "meshes": [{"name": "marker", "primitives": [{
            "attributes": {"POSITION": 0, "NORMAL": 1}, "indices": 2,
            "material": 0}]}],
        "buffers": [{"byteLength": len(binary)}],
        "bufferViews": [
            {"buffer": 0, "byteOffset": 0, "byteLength": count * 12,
             "target": 34962},
            {"buffer": 0, "byteOffset": count * 12, "byteLength": count * 12,
             "target": 34962},
            {"buffer": 0, "byteOffset": count * 24,
             "byteLength": len(indices) * 4, "target": 34963},
        ],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": count,
             "type": "VEC3",
             "min": [min(p[i] for p in positions) for i in range(3)],
             "max": [max(p[i] for p in positions) for i in range(3)]},
            {"bufferView": 1, "componentType": 5126, "count": count,
             "type": "VEC3"},
            {"bufferView": 2, "componentType": 5125, "count": len(indices),
             "type": "SCALAR"},
        ],
    }
    json_chunk = pad(json.dumps(gltf, separators=(",", ":")).encode(), b" ")
    bin_chunk = pad(binary, b"\0")
    length = 12 + 8 + len(json_chunk) + 8 + len(bin_chunk)
    with open(sys.argv[1], "wb") as out:
        out.write(struct.pack("<4sII", b"glTF", 2, length))
        out.write(struct.pack("<I4s", len(json_chunk), b"JSON") + json_chunk)
        out.write(struct.pack("<I4s", len(bin_chunk), b"BIN\0") + bin_chunk)
    print(f"{sys.argv[1]}: {len(gltf['nodes'])} nodes")


if __name__ == "__main__":
    main()
