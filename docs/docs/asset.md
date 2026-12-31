# Asset formats

The game does not read glTF, PNG, TTF or GLSL at run time. `yeschef`, the asset converter, bakes every asset at build time into the files described here. The engine reads only the baked files.

The layout is defined once, in Rust, in `tools/yeschef/format`. `cbindgen` writes it to `sponge/src/asset/format/assetlayout.generated.hpp`, which the C++ readers include. The converter and the engine cannot disagree about a field.

## Rules for every file

* All numbers are little endian. Every struct is `repr(C)` and is written as it sits in memory.
* `magic` is at offset 0 and `version` is at offset 8. They stay there, so a reader can identify a file before it trusts any other byte.
* The engine rejects a version it does not know. It does not migrate, because baked files never ship apart from the executable. After a version bump, bake the assets again.
* Offsets count from the start of the file, unless a field says otherwise.
* A change to a layout, a field order, the meaning of a field or the texture reference convention needs a version bump in the same edit.

## Files and current versions

| File | Magic | Version | Constant | Source |
|---|---|---|---|---|
| Model container, `*.spnga` | `SPNGA` | 21 | `ASSET_VERSION` | `format/src/lib.rs`, `format/src/model.rs` |
| Font, `fonts/*.spnga` | `SPNGF` | 3 | `FONT_VERSION` | `format/src/font.rs` |
| Asset pack index, `assets.spnidx` | `SPNGPK` | 1 | `ARCHIVE_VERSION` | `format/src/archive.rs` |
| Asset pack data, `assets_NNN.spndat` | `SPNGPD` | 1 | `ARCHIVE_VERSION` | `format/src/archive.rs` |
| Shader pack, `shaders/shaders.spnga` | `SPSH` | 3 | `SHADERPACK_VERSION` | `format/src/shaderpack.rs` |
| Texture, environment map, font atlas | KTX2 | n/a | n/a | `format/src/ktx2.rs` |

A build packs every baked file into the asset pack. The engine reads the pack, so the files above are entries of the pack. Scenes and audio are copied unchanged.

## Model container

One file per model. It holds meshes, textures, collision, named points, lights and, when the model has them, nodes, animations and skins.

### File order

1. `AssetHeader`
2. `MeshEntry[mesh_count]`
3. `TextureEntry[texture_count]`
4. `PointEntry[point_count]`
5. `LightEntry[light_count]`
6. `NodeEntry[node_count]`
7. `AnimationEntry[animation_count]`
8. `ChannelEntry[channel_count]`
9. `JointEntry[joint_count]`
10. Blobs: collision, the key times and values of each channel, then for each mesh its vertices, indices, clusters, instances, skin and morph data, then the textures.

Every blob starts on a 16 byte boundary, so a reader can view the buffer in place. A table with a count of 0 takes no space.

### AssetHeader (64 bytes)

| Offset | Field | Type | Meaning |
|---|---|---|---|
| 0 | `magic` | `u8[8]` | `SPNGA\0\0\0` |
| 8 | `version` | `u32` | `ASSET_VERSION` |
| 12 | `vertex_size` | `u32` | `sizeof(PackedVertex)` at bake time. The reader checks it. |
| 16 | `mesh_count` | `u32` | |
| 20 | `texture_count` | `u32` | |
| 24 | `point_count` | `u32` | |
| 28 | `light_count` | `u32` | |
| 32 | `collision_vertex_offset` | `u32` | `f32[3][collision_vertex_count]`, world space |
| 36 | `collision_vertex_count` | `u32` | 0 when the model has no collision |
| 40 | `collision_index_offset` | `u32` | `u32[collision_index_count]` |
| 44 | `collision_index_count` | `u32` | Three per triangle |
| 48 | `node_count` | `u32` | 0 unless the model has animations or skins |
| 52 | `animation_count` | `u32` | |
| 56 | `channel_count` | `u32` | |
| 60 | `joint_count` | `u32` | |

### MeshEntry (320 bytes)

| Offset | Field | Type | Meaning |
|---|---|---|---|
| 0 | `vertex_offset`, `vertex_count` | `u32` | `PackedVertex[vertex_count]` |
| 8 | `index_offset`, `index_count` | `u32` | `u32` indices, triangle list |
| 16 | `cluster_offset`, `cluster_count` | `u32` | `MeshCluster[cluster_count]`, at least 1 |
| 24 | `instance_offset`, `instance_count` | `u32` | `f32[16][instance_count]`, column major. With 0 instances the vertices are in world space and the mesh is drawn once. Otherwise the vertices are in model space and the mesh is drawn once for each matrix. |
| 32 | `driver_node` | `i32` | The node an animation moves this mesh with, or `-1`. The mesh has one instance, its matrix at rest, and its vertices are in node space. |
| 36 | `skin_offset` | `u32` | `SkinVertex[vertex_count]`, or 0 |
| 40 | `morph_offset` | `u32` | `MorphDelta[vertex_count * morph_target_count]`, or 0 |
| 44 | `morph_target_count` | `u32` | At most 4 |
| 48 | `morph_node` | `i32` | The node whose weights the channels animate, or `-1` |
| 52 | `morph_weights` | `f32[4]` | The weights at rest. The first `morph_target_count` count. |
| 68 | `texture_index` | `i32[6]` | Index into the texture table, or `-1` for an empty slot |
| 92 | `metallic_factor` | `f32` | |
| 96 | `roughness_factor` | `f32` | |
| 100 | `clearcoat_factor` | `f32` | `KHR_materials_clearcoat` |
| 104 | `clearcoat_roughness_factor` | `f32` | |
| 108 | `alpha_mode` | `u32` | 0 opaque, 1 mask, 2 blend |
| 112 | `alpha_cutoff` | `f32` | For mask, else 0 |
| 116 | `double_sided` | `u32` | 0 or 1 |
| 120 | `shading` | `u32` | 0 lit, 1 unlit (`KHR_materials_unlit`) |
| 124 | `base_color_factor` | `f32[4]` | Linear RGBA |
| 140 | `diffuse_transmission` | `f32[4]` | RGB is the color, W is the factor |
| 156 | `emissive_factor` | `f32[3]` | Linear. Scales the emissive texture, or is the emission with none. |
| 168 | `normal_scale` | `f32` | Scales the XY of a tangent space normal |
| 172 | `occlusion_strength` | `f32` | 0 to 1 |
| 176 | `uv_transforms` | `MeshUvTransforms` | Six `UvTransform`, 144 bytes |

The texture slots are, in order: albedo, normal, occlusion, emissive, metallic and roughness, diffuse transmission. `uv_transforms` has the same order.

A mesh that a skin moves keeps its vertices as the file has them, with one instance, the identity. It has one LOD0 cluster. A mesh with morph targets also has one LOD0 cluster.

### PackedVertex (32 bytes)

| Offset | Field | Type | Meaning |
|---|---|---|---|
| 0 | `position` | `f32[3]` | |
| 12 | `tex_coords` | `f32[2]` | Kept as floats, because UVs can reach 32 |
| 20 | `normal` | `u32` | Signed normalized 10:10:10:2. W is unused. |
| 24 | `tangent` | `u32` | Signed normalized 10:10:10:2. W is the bitangent sign, `-1` or `1`. |
| 28 | `color` | `u32` | glTF `COLOR_0`, four unsigned normalized bytes, red in the lowest. `0xFFFFFFFF` when the mesh has none. |

Shaders read the normal and tangent as vectors and must normalize them.

### MeshCluster (52 bytes)

A mesh carries a cluster LOD hierarchy over one vertex range. A cluster is a range of the mesh indices.

| Offset | Field | Type | Meaning |
|---|---|---|---|
| 0 | `first_index` | `u32` | |
| 4 | `index_count` | `u32` | |
| 8 | `depth` | `u32` | 0 is LOD0 |
| 12 | `bounds` | `ClusterBounds` | The cluster |
| 32 | `parent` | `ClusterBounds` | The coarser cluster it merges into |

`ClusterBounds` is 20 bytes: `center` (`f32[3]`), `radius` and `error`, all `f32`. The error is how far the simplified surface can be from LOD0, in model units. A view draws a cluster when its error test passes for `bounds` and fails for `parent`. `bounds.error` is 0 for a LOD0 cluster. `parent.error` is `FLT_MAX` for a cluster with no coarser version.

### SkinVertex (12 bytes) and MorphDelta (24 bytes)

| Struct | Field | Type | Meaning |
|---|---|---|---|
| `SkinVertex` | `joints` (0) | `u16[4]` | Indices into the model's joint table, not into one skin |
| | `weights` (8) | `u32` | Four unsigned normalized bytes that add up to 255, or all 0 |
| `MorphDelta` | `position` (0) | `f32[3]` | Added to the position, times the target weight |
| | `normal` (12) | `f32[3]` | Added to the normal, which is then normalized |

The morph deltas of one vertex are together: all targets of vertex 0, then vertex 1.

### Textures

`TextureEntry` is 8 bytes: `offset` and `size`. Each texture is one whole KTX2 file. An image is stored once, with the encoding of the first slot that uses it.

| Slot kind | Slots | Encoding |
|---|---|---|
| Color | albedo, emissive | BC7, mip chain filtered in sRGB space |
| Normal | normal | BC5 (XY only), the shader rebuilds Z |
| Linear | occlusion, metallic and roughness, diffuse transmission | BC7, mip chain filtered in linear space |

`UvTransform` (24 bytes) is `KHR_texture_transform` plus the sampler wrap modes: `offset` (`f32[2]`), `scale` (`f32[2]`), `rotation` (`f32`, radians), `wrap_s` and `wrap_t` (`u8`), and 2 bytes of padding. The matrix is `translate(offset) * rotate(rotation) * scale(scale)`. Wrap modes: 0 repeat, 1 mirrored repeat, 2 clamp to edge. A zeroed transform repeats.

### Points and lights

| Struct | Size | Fields |
|---|---|---|
| `PointEntry` | 100 | `kind` (`u32`: 0 spawn, 1 trigger), `name` (`u8[32]`, padded with zeros), `world` (`f32[16]`, column major) |
| `LightEntry` | 96 | `kind` (`u32`: 0 point, 1 spot), `color` (`f32[3]`), `intensity` (candela), `range` (world units, 0 for none), `inner_cone_angle` and `outer_cone_angle` (radians, 0 for a point light), `world` (`f32[16]`, column major, a spot light shines along -Z) |

### Nodes, animations and skins

These tables exist only for a model with animations or skins.

| Struct | Size | Fields |
|---|---|---|
| `NodeEntry` | 44 | `parent` (`i32`, -1 for a root), `translation` (`f32[3]`), `rotation` (`f32[4]`, unit quaternion x y z w), `scale` (`f32[3]`), all at rest |
| `AnimationEntry` | 44 | `name` (`u8[32]`), `duration` (seconds), `first_channel`, `channel_count` |
| `ChannelEntry` | 28 | `node`, `path`, `interpolation`, `key_count`, `times_offset`, `values_offset`, `width` |
| `JointEntry` | 68 | `node` (`u32`), `inverse_bind` (`f32[16]`, column major) |

* `path`: 0 translation, 1 rotation, 2 scale, 3 weights.
* `interpolation`: 0 step, 1 linear, 2 cubic spline.
* `times_offset` points to `f32[key_count]`, in seconds, rising. `values_offset` points to `f32[key_count * width]`, or `f32[key_count * 3 * width]` for a cubic spline, which stores the in tangent, the value and the out tangent for each key.
* `width` is 3 for a translation or a scale, 4 for a rotation, and for weights the number of morph targets of the node.

## Shader pack

All numbers are little endian `u32`. The shaders are sorted by name.

```text
magic "SPSH" | version | count
count times: name length | name | SPIR-V length | SPIR-V
```

Lengths are in bytes. The SPIR-V is whole words. The shader name is the manifest name, for example `pbr.vert`.

## Font file

A font file has the shaping tables, then the glyph atlas as a whole KTX2 file at the end.

1. `FontHeader` (44 bytes)
2. `FontSlotEntry[slot_map_count]`, then `FontSlotEntry[tabular_map_count]` (8 bytes each: `codepoint`, `slot`)
3. For each size: `FontSizeHeader` (16 bytes), `i32` advances (one per slot), `FontGlyph` (32 bytes each, `slot * 4 + phase`), then `FontKerningEntry[kerning_count]` (8 bytes each)
4. The KTX2 atlas

| Offset | `FontHeader` field | Type |
|---|---|---|
| 0 | `magic` (`SPNGF\0\0\0`) | `u8[8]` |
| 8 | `version` | `u32` |
| 12 | `slot_count`, `slot_map_count`, `tabular_map_count`, `size_count` | `u32` |
| 28 | `ktx2_offset`, `ktx2_size` | `u32` |
| 36 | `source_hash` | `u8[8]`, FNV-1a of the source font |

* Advances and kerning are 26.6 fixed point.
* Each glyph is baked at 4 horizontal subpixel positions (`SUBPIXEL_PHASES`).
* Glyphs are numbered by slot. Slot 0 is the missing glyph.
* `FontKerningEntry.pair` is `first slot << 16 | second slot`.
* The atlas can be edited. `yeschef --extract-atlas` and `--insert-atlas` change only the KTX2 part, and the layout ID of the tables stays the same.

## Asset pack

The pack is one index, `assets.spnidx`, and numbered data files, `assets_000.spndat`, `assets_001.spndat` and so on. Each entry is one complete baked file.

**Index:**

1. `ArchiveHeader` (32 bytes): `magic` (`SPNGPK\0\0`), `version`, `entry_count`, `data_file_count`, `names_size` (all `u32`, at offsets 8, 12, 16, 20), `build_id` (`u64` at 24)
2. `u64` size of each data file
3. `ArchiveEntry[entry_count]` (40 bytes each)
4. The names, packed with no separator

| Offset | `ArchiveEntry` field | Type |
|---|---|---|
| 0 | `name_offset`, `name_size` | `u32`, from the start of the names block |
| 8 | `data_file` | `u32` |
| 12 | `compression` | `u32`, only 0 (none) is accepted |
| 16 | `offset` | `u64`, from the start of the data file |
| 24 | `size` | `u64`, stored bytes |
| 32 | `raw_size` | `u64`, equals `size` when `compression` is 0 |

**Data file:** `ArchiveDataHeader` (24 bytes): `magic` (`SPNGPD\0\0`), `version`, `data_file` (`u32`, at 8 and 12), `build_id` (`u64` at 16). Every entry starts on a multiple of 4096 bytes.

Names use `/` and have no leading `/`. Entries are in the order of their name bytes. The `build_id` is the same in the index and in each data file of one build. An entry larger than `pack.max_file_size` in the manifest (1 GiB by default) gets a data file of its own.

## Changing a format

1. Edit the layout in `tools/yeschef/format/src`.
2. Bump the version constant in the same edit.
3. Run `UPDATE_LAYOUT_HEADER=1 cargo test` in `tools/yeschef` to rewrite the generated C++ header. `cargo test` fails when the header is stale.
4. Update the size asserts at the end of `lib.rs`, the reader in `sponge/src/asset/format`, and the changelog below.
5. Rebuild. The build bakes every asset again.

## Changelog

### Model container

Versions 1 to 9 were defined in C++ (`assetformat.hpp`) and written by the earlier converter, `assetconv`. The layout moved to the Rust format crate at version 9.

| Version | Change | Date |
|---|---|---|
| 1 | First format. Header (magic, version, vertex size, mesh count, texture count), mesh entries with vertex and index offsets, 5 texture indices, metallic and roughness factors and a UV transform per slot, texture entries, then blobs. | 09/12/2026 |
| 2 | `KHR_materials_clearcoat` factor and roughness in the mesh entry. | 10/04/2026 |
| 3 | `KHR_materials_diffuse_transmission` color and factor, and a sixth texture slot for its strength texture. | 10/04/2026 |
| 4 | `base_color_factor`, linear RGBA. | 10/04/2026 |
| 5 | `alpha_cutoff` for `alphaMode` MASK. | 10/05/2026 |
| 6 | `alpha_mode`. BLEND still loaded as opaque. | 10/05/2026 |
| 7 | `double_sided`. | 10/05/2026 |
| 8 | Cluster LOD hierarchy: a `MeshCluster` table for each mesh, LOD0 first. | 10/18/2026 |
| 9 | Normal and tangent packed to signed 10:10:10:2. The vertex goes from 48 to 28 bytes. | 10/18/2026 |
| 10 | Collision mesh (world space) and the point table (spawn and trigger). The header goes from 24 to 44 bytes. | 12/29/2026 |
| 11 | `emissive_factor`, `normal_scale` and `occlusion_strength`. The mesh entry goes from 204 to 224 bytes. | 12/29/2026 |
| 12 | Light table (`KHR_lights_punctual` point and spot lights). The header goes to 48 bytes. | 12/30/2026 |
| 13 | A shared mesh is stored once, with a matrix for each placement (`instance_offset`, `instance_count`). The mesh entry goes to 232 bytes. | 12/30/2026 |
| 14 to 17 | One change, so no file with 14, 15 or 16 was made on `main`. `KHR_texture_transform` rotation and sampler wrap modes (`UvTransform` goes from 16 to 24 bytes), `shading` for `KHR_materials_unlit`, and `COLOR_0` in the vertex (28 to 32 bytes). The mesh entry goes to 284 bytes. | 12/30/2026 |
| 18 | `alpha_mode` 2 (blend) is baked as its own mode instead of opaque. No size change. | 12/30/2026 |
| 19 | Node animation: node, animation and channel tables, and `driver_node` on the mesh entry. The header goes to 60 bytes and the mesh entry to 288 bytes. | 12/30/2026 |
| 20 | Skins: the joint table, `SkinVertex` data and `skin_offset`. The header goes to 64 bytes and the mesh entry to 292 bytes. | 12/30/2026 |
| 21 | Morph targets: `MorphDelta`, the weights channel path, `width` on the channel (24 to 28 bytes), and the morph fields on the mesh entry (to 320 bytes). | 12/30/2026 |

Version 21 is the current version. A change to the manifest or to yeschef, without a layout change, does not bump it.

### Font file

| Version | Change | Date |
|---|---|---|
| 1 | Font table layout in the format crate. | 11/03/2026 |
| 2 | The shaping tables and the atlas are one `.spnga` file. | 11/25/2026 |
| 3 | The header holds `source_hash`, so a saved atlas can be matched to its font. | 11/25/2026 |

### Asset pack

| Version | Change | Date |
|---|---|---|
| 1 | Index and numbered data files. | 11/25/2026 |

### Shader pack

| Version | Change |
|---|---|
| 1 | A text pack separated by NUL bytes, with no header. |
| 2 | Text shaders and SPIR-V. |
| 3 | SPIR-V only, with a header. |
