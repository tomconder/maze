# Asset formats

The game reads only baked asset files, and it never reads glTF, PNG, TTF or GLSL at run time. To bake an asset means to convert a source file into the engine's own format, and `yeschef`, the asset converter, does this for every asset during the build. The sections below describe the baked files, and the page ends with a changelog for each format version.

The layout of each file is defined once, in Rust, in `tools/yeschef/format`. The tool `cbindgen` writes the layout to `sponge/src/asset/format/assetlayout.generated.hpp`, which the C++ readers include, so the converter and the engine cannot disagree about a field.

## Rules for every file

All numbers are little endian, which means the least significant byte comes first. Every struct is `repr(C)` and is written to the file as it sits in memory. Offsets count from the start of the file, unless a field says otherwise.

Each file starts with a `magic` value at offset 0, which is a fixed tag that identifies the file type, and a `version` at offset 8. They never move, so a reader can identify a file before it trusts any other byte. The engine rejects a version it does not know, and it does not migrate old files, because baked files never ship apart from the executable. After a version bump, bake the assets again.

A change to a layout, a field order, the meaning of a field or the texture reference convention needs a version bump in the same edit.

## Files and current versions

| File | Magic | Version | Constant | Source |
|---|---|---|---|---|
| Model container, `*.spnga` | `SPNGA` | 21 | `ASSET_VERSION` | `format/src/lib.rs`, `format/src/model.rs` |
| Font, `fonts/*.spnga` | `SPNGF` | 3 | `FONT_VERSION` | `format/src/font.rs` |
| Asset pack index, `assets.spnidx` | `SPNGPK` | 1 | `ARCHIVE_VERSION` | `format/src/archive.rs` |
| Asset pack data, `assets_NNN.spndat` | `SPNGPD` | 1 | `ARCHIVE_VERSION` | `format/src/archive.rs` |
| Shader pack, `shaders/shaders.spnga` | `SPSH` | 3 | `SHADERPACK_VERSION` | `format/src/shaderpack.rs` |
| Texture, environment map, font atlas | KTX2 | none | none | `format/src/ktx2.rs` |

A build packs every baked file into the asset pack, and the engine reads the pack. The files in the table above are therefore entries of the pack. Scenes and audio are copied into the pack unchanged. KTX2 is the Khronos texture container. It is a standard format with its own identifier, so the table lists no magic or version for it.

## Model container

A model container holds one model. It has meshes, textures, collision, named points and lights, and it has nodes, animations and skins when the model uses them.

### File order

The tables come first, in this order, and the data blobs follow them.

```text
AssetHeader
MeshEntry[mesh_count]
TextureEntry[texture_count]
PointEntry[point_count]
LightEntry[light_count]
NodeEntry[node_count]
AnimationEntry[animation_count]
ChannelEntry[channel_count]
JointEntry[joint_count]
blobs: collision, channel times and values, then per mesh its vertices,
       indices, clusters, instances, skin and morph data, then the textures
```

Every blob starts on a 16 byte boundary, so a reader can view the buffer in place. A table with a count of 0 takes no space.

### AssetHeader (64 bytes)

| Offset | Field | Type | Meaning |
|---|---|---|---|
| 0 | `magic` | `u8[8]` | `SPNGA\0\0\0` |
| 8 | `version` | `u32` | `ASSET_VERSION` |
| 12 | `vertex_size` | `u32` | `sizeof(PackedVertex)` at bake time, which the reader checks |
| 16 | `mesh_count` | `u32` | |
| 20 | `texture_count` | `u32` | |
| 24 | `point_count` | `u32` | |
| 28 | `light_count` | `u32` | |
| 32 | `collision_vertex_offset` | `u32` | `f32[3][collision_vertex_count]`, in world space |
| 36 | `collision_vertex_count` | `u32` | 0 when the model has no collision |
| 40 | `collision_index_offset` | `u32` | `u32[collision_index_count]` |
| 44 | `collision_index_count` | `u32` | Three for each triangle |
| 48 | `node_count` | `u32` | 0 unless the model has animations or skins |
| 52 | `animation_count` | `u32` | |
| 56 | `channel_count` | `u32` | |
| 60 | `joint_count` | `u32` | |

### MeshEntry (320 bytes)

| Offset | Field | Type | Meaning |
|---|---|---|---|
| 0 | `vertex_offset`, `vertex_count` | `u32` | `PackedVertex[vertex_count]` |
| 8 | `index_offset`, `index_count` | `u32` | `u32` indices of a triangle list |
| 16 | `cluster_offset`, `cluster_count` | `u32` | `MeshCluster[cluster_count]`, at least 1 |
| 24 | `instance_offset`, `instance_count` | `u32` | `f32[16][instance_count]`, column major model matrices. With 0 instances the vertices are in world space and the mesh is drawn once. Otherwise the vertices are in model space and the mesh is drawn once for each matrix. |
| 32 | `driver_node` | `i32` | The node that an animation uses to move this mesh, or `-1`. The mesh has one instance, its matrix at rest, and its vertices are in node space. |
| 36 | `skin_offset` | `u32` | `SkinVertex[vertex_count]`, or 0 |
| 40 | `morph_offset` | `u32` | `MorphDelta[vertex_count * morph_target_count]`, or 0 |
| 44 | `morph_target_count` | `u32` | At most 4 |
| 48 | `morph_node` | `i32` | The node whose weights the channels animate, or `-1` |
| 52 | `morph_weights` | `f32[4]` | The weights at rest. Only the first `morph_target_count` values are used. |
| 68 | `texture_index` | `i32[6]` | An index into the texture table, or `-1` for an empty slot |
| 92 | `metallic_factor` | `f32` | |
| 96 | `roughness_factor` | `f32` | |
| 100 | `clearcoat_factor` | `f32` | `KHR_materials_clearcoat` |
| 104 | `clearcoat_roughness_factor` | `f32` | |
| 108 | `alpha_mode` | `u32` | 0 opaque, 1 mask, 2 blend |
| 112 | `alpha_cutoff` | `f32` | Used for mask, otherwise 0 |
| 116 | `double_sided` | `u32` | 0 or 1 |
| 120 | `shading` | `u32` | 0 lit, 1 unlit (`KHR_materials_unlit`) |
| 124 | `base_color_factor` | `f32[4]` | Linear RGBA |
| 140 | `diffuse_transmission` | `f32[4]` | RGB is the color, and W is the factor |
| 156 | `emissive_factor` | `f32[3]` | Linear. It scales the emissive texture, or it is the emission when there is no texture. |
| 168 | `normal_scale` | `f32` | Scales the XY of a tangent space normal |
| 172 | `occlusion_strength` | `f32` | 0 to 1 |
| 176 | `uv_transforms` | `MeshUvTransforms` | Six `UvTransform` values, 144 bytes in total |

The six texture slots are, in order, albedo, normal, occlusion, emissive, metallic and roughness, and diffuse transmission. The six `uv_transforms` are in the same order.

A mesh that a skin moves keeps its vertices as the file has them, and it has one instance, the identity. Both a skinned mesh and a mesh with morph targets have a single LOD0 cluster.

### PackedVertex (32 bytes)

| Offset | Field | Type | Meaning |
|---|---|---|---|
| 0 | `position` | `f32[3]` | |
| 12 | `tex_coords` | `f32[2]` | Stored as floats, because UVs can reach 32 |
| 20 | `normal` | `u32` | Signed normalized 10:10:10:2, and W is unused |
| 24 | `tangent` | `u32` | Signed normalized 10:10:10:2, and W is the bitangent sign, `-1` or `1` |
| 28 | `color` | `u32` | glTF `COLOR_0` as four unsigned normalized bytes, with red in the lowest byte. The value is `0xFFFFFFFF` when the mesh has no color. |

Signed normalized 10:10:10:2 packs three 10 bit signed values and one 2 bit value into 32 bits, and each value maps to the range -1 to 1. Shaders read the normal and tangent as vectors, and they must normalize them.

### MeshCluster (52 bytes)

A mesh carries a cluster LOD hierarchy over one vertex range. LOD means level of detail, and a cluster is a range of the mesh indices that the game can draw in place of a finer range.

| Offset | Field | Type | Meaning |
|---|---|---|---|
| 0 | `first_index` | `u32` | |
| 4 | `index_count` | `u32` | |
| 8 | `depth` | `u32` | 0 is LOD0 |
| 12 | `bounds` | `ClusterBounds` | The cluster |
| 32 | `parent` | `ClusterBounds` | The coarser cluster that this cluster merges into |

`ClusterBounds` is 20 bytes and has three `f32` fields, `center` (three values), `radius` and `error`. The error is how far the simplified surface can be from LOD0, in model units. A view draws a cluster when its error test passes for `bounds` and fails for `parent`. The `bounds.error` of a LOD0 cluster is 0, and the `parent.error` of a cluster with no coarser version is `FLT_MAX`.

### SkinVertex (12 bytes) and MorphDelta (24 bytes)

| Struct | Field | Type | Meaning |
|---|---|---|---|
| `SkinVertex` | `joints` (offset 0) | `u16[4]` | Indices into the joint table of the model, not into one skin |
| | `weights` (offset 8) | `u32` | Four unsigned normalized bytes that add up to 255, or all 0 |
| `MorphDelta` | `position` (offset 0) | `f32[3]` | Added to the position, multiplied by the weight of the target |
| | `normal` (offset 12) | `f32[3]` | Added to the normal, which is then normalized |

The morph deltas of one vertex are stored together, so the file has all targets of vertex 0, then all targets of vertex 1, and so on.

### Textures

`TextureEntry` is 8 bytes and has an `offset` and a `size`. Each texture is one whole KTX2 file. An image is stored once, with the encoding of the first slot that uses it. BC7 and BC5 are block compression formats that the GPU reads directly, and a mip chain is the set of smaller copies of an image.

| Slot kind | Slots | Encoding |
|---|---|---|
| Color | albedo, emissive | BC7, with the mip chain filtered in sRGB space |
| Normal | normal | BC5 with X and Y only, and the shader rebuilds Z |
| Linear | occlusion, metallic and roughness, diffuse transmission | BC7, with the mip chain filtered in linear space |

`UvTransform` is 24 bytes. It holds the `KHR_texture_transform` values and the sampler wrap modes, which are `offset` (`f32[2]`), `scale` (`f32[2]`), `rotation` (`f32`, in radians), `wrap_s` and `wrap_t` (`u8`) and 2 bytes of padding. The matrix is `translate(offset) * rotate(rotation) * scale(scale)`. The wrap modes are 0 for repeat, 1 for mirrored repeat and 2 for clamp to edge, and a zeroed transform repeats.

### Points and lights

| Struct | Size | Fields |
|---|---|---|
| `PointEntry` | 100 | `kind` (`u32`, 0 spawn or 1 trigger), `name` (`u8[32]`, padded with zeros), `world` (`f32[16]`, column major) |
| `LightEntry` | 96 | `kind` (`u32`, 0 point or 1 spot), `color` (`f32[3]`), `intensity` (candela), `range` (world units, 0 for none), `inner_cone_angle` and `outer_cone_angle` (radians, 0 for a point light), `world` (`f32[16]`, column major, and a spot light shines along -Z) |

### Nodes, animations and skins

A model has the node, animation, channel and joint tables only when it has animations or skins.

| Struct | Size | Fields |
|---|---|---|
| `NodeEntry` | 44 | `parent` (`i32`, -1 for a root), `translation` (`f32[3]`), `rotation` (`f32[4]`, a unit quaternion in the order x y z w), `scale` (`f32[3]`), all at rest |
| `AnimationEntry` | 44 | `name` (`u8[32]`), `duration` (seconds), `first_channel`, `channel_count` |
| `ChannelEntry` | 28 | `node`, `path`, `interpolation`, `key_count`, `times_offset`, `values_offset`, `width` |
| `JointEntry` | 68 | `node` (`u32`), `inverse_bind` (`f32[16]`, column major) |

The `path` of a channel is 0 for translation, 1 for rotation, 2 for scale and 3 for weights. The `interpolation` is 0 for step, 1 for linear and 2 for cubic spline. The `times_offset` points to `f32[key_count]`, in seconds and in rising order. The `values_offset` points to `f32[key_count * width]`, or to `f32[key_count * 3 * width]` for a cubic spline, which stores the in tangent, the value and the out tangent for each key. The `width` is 3 for a translation or a scale, 4 for a rotation, and the number of morph targets of the node for weights.

## Shader pack

All numbers in the shader pack are little endian `u32`, and the shaders are sorted by name. SPIR-V is the binary shader format that Vulkan loads.

```text
magic "SPSH" | version | count
count times: name length | name | SPIR-V length | SPIR-V
```

Lengths are in bytes, and the SPIR-V is a whole number of 4 byte words. The name of a shader is its manifest name, for example `pbr.vert`.

## Font file

A font file holds the shaping tables first, and it ends with the glyph atlas as a whole KTX2 file. It has these parts, in order.

```text
FontHeader (44 bytes)
FontSlotEntry[slot_map_count], then FontSlotEntry[tabular_map_count]   (8 bytes each)
for each size:
    FontSizeHeader (16 bytes)
    i32 advances, one for each slot
    FontGlyph (32 bytes each), at index slot * 4 + phase
    FontKerningEntry[kerning_count]   (8 bytes each)
KTX2 atlas
```

| Offset | `FontHeader` field | Type |
|---|---|---|
| 0 | `magic` (`SPNGF\0\0\0`) | `u8[8]` |
| 8 | `version` | `u32` |
| 12 | `slot_count`, `slot_map_count`, `tabular_map_count`, `size_count` | `u32` |
| 28 | `ktx2_offset`, `ktx2_size` | `u32` |
| 36 | `source_hash` | `u8[8]`, the FNV-1a hash of the source font |

A `FontSlotEntry` holds a `codepoint` and its `slot`. Glyphs are numbered by slot, and slot 0 is the missing glyph. Advances and kerning use 26.6 fixed point, which means the value is a number of 1/64 pixel steps. Each glyph is baked at 4 horizontal subpixel positions (`SUBPIXEL_PHASES`), called phases. The `pair` of a `FontKerningEntry` is `first slot << 16 | second slot`.

The atlas can be edited without changing the tables. The commands `yeschef --extract-atlas` and `--insert-atlas` change only the KTX2 part, and the layout ID of the tables stays the same.

## Asset pack

The pack is one index, `assets.spnidx`, and numbered data files, `assets_000.spndat`, `assets_001.spndat` and so on. Each entry is one complete baked file.

**Index:**

```text
ArchiveHeader (32 bytes)
u64 size of each data file
ArchiveEntry[entry_count]   (40 bytes each)
names, packed with no separator
```

| Offset | `ArchiveHeader` field | Type |
|---|---|---|
| 0 | `magic` (`SPNGPK\0\0`) | `u8[8]` |
| 8 | `version`, `entry_count`, `data_file_count`, `names_size` | `u32` |
| 24 | `build_id` | `u64` |

| Offset | `ArchiveEntry` field | Type |
|---|---|---|
| 0 | `name_offset`, `name_size` | `u32`, counted from the start of the names block |
| 8 | `data_file` | `u32` |
| 12 | `compression` | `u32`, and only 0 (none) is accepted |
| 16 | `offset` | `u64`, counted from the start of the data file |
| 24 | `size` | `u64`, the stored bytes |
| 32 | `raw_size` | `u64`, which equals `size` when `compression` is 0 |

**Data file:** it starts with `ArchiveDataHeader` (24 bytes), which holds `magic` (`SPNGPD\0\0`), `version` and `data_file` (`u32` at offsets 8 and 12), and `build_id` (`u64` at offset 16). Every entry starts on a multiple of 4096 bytes.

Names use `/` as the separator and have no leading `/`, and the entries are in the order of their name bytes. The `build_id` is the same in the index and in each data file of one build. An entry larger than `pack.max_file_size` in the manifest, which is 1 GiB by default, gets a data file of its own.

## Changing a format

First, edit the layout in `tools/yeschef/format/src`, and bump the version constant in the same edit. Second, run `UPDATE_LAYOUT_HEADER=1 cargo test` in `tools/yeschef` to rewrite the generated C++ header, because `cargo test` fails when the header is stale. Third, update the size asserts at the end of `lib.rs`, the reader in `sponge/src/asset/format`, and the changelog below. Fourth, rebuild, and the build bakes every asset again.

## Changelog

### Model container

The earlier converter, `assetconv`, wrote versions 1 to 9, and the layout was defined in C++ in `assetformat.hpp`. The layout moved to the Rust format crate at version 9.

| Version | Change | Date |
|---|---|---|
| 1 | The first format has a header with the magic, version, vertex size, mesh count and texture count, then the mesh entries, the texture entries and the data blobs. Each mesh entry holds the vertex and index offsets, 5 texture indices, the metallic and roughness factors, and a UV transform for each slot. | 09/12/2026 |
| 2 | The mesh entry stores the `KHR_materials_clearcoat` factor and roughness. | 10/04/2026 |
| 3 | The mesh entry stores the `KHR_materials_diffuse_transmission` color and factor, and a sixth texture slot holds its strength texture. | 10/04/2026 |
| 4 | The mesh entry stores `base_color_factor` as linear RGBA. | 10/04/2026 |
| 5 | The mesh entry stores `alpha_cutoff` for `alphaMode` MASK. | 10/05/2026 |
| 6 | The mesh entry stores `alpha_mode`, and BLEND materials still loaded as opaque. | 10/05/2026 |
| 7 | The mesh entry stores `double_sided`. | 10/05/2026 |
| 8 | Each mesh gets a table of `MeshCluster` entries for the cluster LOD hierarchy, with LOD0 first. | 10/18/2026 |
| 9 | The normal and tangent are packed to signed 10:10:10:2, so the vertex shrinks from 48 to 28 bytes. | 10/18/2026 |
| 10 | The file gains the collision mesh, in world space, and a table of points (spawn and trigger), so the header grows from 24 to 44 bytes. | 12/29/2026 |
| 11 | The mesh entry stores `emissive_factor`, `normal_scale` and `occlusion_strength`, so it grows from 204 to 224 bytes. | 12/29/2026 |
| 12 | A light table holds the `KHR_lights_punctual` point and spot lights, and the header grows to 48 bytes. | 12/30/2026 |
| 13 | A mesh that several nodes share is stored once, with a matrix for each placement (`instance_offset` and `instance_count`), so the mesh entry grows to 232 bytes. | 12/30/2026 |
| 14 to 17 | One change moved the version from 13 to 17, so no file with version 14, 15 or 16 was made on `main`. The change added `KHR_texture_transform` rotation and sampler wrap modes (`UvTransform` grew from 16 to 24 bytes), `shading` for `KHR_materials_unlit`, and `COLOR_0` in the vertex (28 to 32 bytes). The mesh entry grew to 284 bytes. | 12/30/2026 |
| 18 | BLEND materials are baked as `alpha_mode` 2 and no longer as opaque. No size changed. | 12/30/2026 |
| 19 | Node animation adds the node, animation and channel tables, and `driver_node` on the mesh entry. The header grows to 60 bytes and the mesh entry to 288 bytes. | 12/30/2026 |
| 20 | Skins add the joint table, the `SkinVertex` data and `skin_offset`. The header grows to 64 bytes and the mesh entry to 292 bytes. | 12/30/2026 |
| 21 | Morph targets add `MorphDelta`, the weights channel path, `width` on the channel (24 to 28 bytes) and the morph fields on the mesh entry (to 320 bytes). | 12/30/2026 |

Version 21 is the current version. A change to the manifest or to yeschef that does not change a layout does not bump the version.

### Font file

| Version | Change | Date |
|---|---|---|
| 1 | The font table layout is defined in the format crate. | 11/03/2026 |
| 2 | The shaping tables and the atlas are stored in one `.spnga` file. | 11/25/2026 |
| 3 | The header gains `source_hash`, so a saved atlas can be matched to its font. | 11/25/2026 |

### Asset pack

| Version | Change | Date |
|---|---|---|
| 1 | The index and the numbered data files are defined. | 11/25/2026 |

### Shader pack

| Version | Change |
|---|---|
| 1 | The pack was text separated by NUL bytes, with no header. |
| 2 | The pack held text shaders as well as SPIR-V. |
| 3 | The pack holds SPIR-V only, and it has a header. |
