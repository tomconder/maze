"""Writes the glTF binary used by assets/scenes/worlddata.yaml.

It holds what a game world needs besides drawn meshes, named by the
conventions of the glTF importer (tools/yeschef/yeschef/src/import.rs):
  floor, wall    drawn scenery.
  floor_col      collision for the floor, the same mesh as floor.
  wall_col       collision for the wall, a bigger box than the wall, so a
                 build that draws it by mistake shows.
  start          an empty node, extras type spawn, 6 units before the wall.
  door           an empty node, extras type trigger, at the wall.

Standard library only, and the output is the same on every run.

Usage: python tools/scripts/make_world_data_test.py <output.glb>
"""

import json
import struct
import sys

# Faces of a box: normal, then the corners as (x, y, z) picks of min or max
# (0 or 1), counter-clockwise seen from outside.
BOX_FACES = [
    ((1, 0, 0), [(1, 0, 0), (1, 0, 1), (1, 1, 1), (1, 1, 0)]),
    ((-1, 0, 0), [(0, 0, 1), (0, 0, 0), (0, 1, 0), (0, 1, 1)]),
    ((0, 1, 0), [(0, 1, 0), (1, 1, 0), (1, 1, 1), (0, 1, 1)]),
    ((0, -1, 0), [(0, 0, 1), (1, 0, 1), (1, 0, 0), (0, 0, 0)]),
    ((0, 0, 1), [(1, 0, 1), (0, 0, 1), (0, 1, 1), (1, 1, 1)]),
    ((0, 0, -1), [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0)]),
]


def box(low, high):
    positions, normals, indices = [], [], []
    for normal, corners in BOX_FACES:
        first = len(positions)
        for corner in corners:
            positions.append(tuple(high[i] if corner[i] else low[i]
                                   for i in range(3)))
            normals.append(normal)
        indices += [first, first + 1, first + 2, first, first + 2, first + 3]
    return positions, normals, indices


def pad(data, fill):
    return data + fill * (-len(data) % 4)


def main():
    floor = box((-10, -0.2, -10), (10, 0, 10))
    wall = box((5, 0, -4), (6, 3, 4))
    wall_col = box((4, 0, -4.5), (7, 4, 4.5))

    binary = b""
    views, accessors = [], []

    def add(data, target, component_type, kind, count, bounds=None):
        nonlocal binary
        views.append({"buffer": 0, "byteOffset": len(binary),
                      "byteLength": len(data), "target": target})
        accessor = {"bufferView": len(views) - 1,
                    "componentType": component_type, "count": count,
                    "type": kind}
        if bounds:
            accessor["min"], accessor["max"] = bounds
        accessors.append(accessor)
        binary += data
        return len(accessors) - 1

    def primitive(mesh, material):
        positions, normals, indices = mesh
        bounds = ([min(p[i] for p in positions) for i in range(3)],
                  [max(p[i] for p in positions) for i in range(3)])
        position = add(b"".join(struct.pack("<3f", *p) for p in positions),
                       34962, 5126, "VEC3", len(positions), bounds)
        normal = add(b"".join(struct.pack("<3f", *n) for n in normals),
                     34962, 5126, "VEC3", len(normals))
        index = add(b"".join(struct.pack("<I", i) for i in indices),
                    34963, 5125, "SCALAR", len(indices))
        return {"attributes": {"POSITION": position, "NORMAL": normal},
                "indices": index, "material": material}

    gltf = {
        "asset": {"version": "2.0",
                  "generator": "tools/scripts/make_world_data_test.py"},
        "scene": 0,
        "scenes": [{"nodes": [0, 1, 2, 3, 4, 5]}],
        "nodes": [
            {"name": "floor", "mesh": 0},
            {"name": "floor_col", "mesh": 0},
            {"name": "wall", "mesh": 1},
            {"name": "wall_col", "mesh": 2},
            {"name": "start", "translation": [-6, 1.7, 0],
             "extras": {"type": "spawn"}},
            {"name": "door", "translation": [5, 1, 0],
             "extras": {"type": "trigger"}},
        ],
        "materials": [
            {"name": "floor", "pbrMetallicRoughness": {
                "baseColorFactor": [0.35, 0.37, 0.4, 1.0],
                "metallicFactor": 0.0, "roughnessFactor": 0.8}},
            {"name": "wall", "pbrMetallicRoughness": {
                "baseColorFactor": [0.7, 0.3, 0.2, 1.0],
                "metallicFactor": 0.0, "roughnessFactor": 0.6}},
        ],
        "meshes": [
            {"name": "floor", "primitives": [primitive(floor, 0)]},
            {"name": "wall", "primitives": [primitive(wall, 1)]},
            {"name": "wall_col", "primitives": [primitive(wall_col, 1)]},
        ],
        "buffers": [{"byteLength": len(binary)}],
        "bufferViews": views,
        "accessors": accessors,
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
