# glTF support plan

The goal is to load a complete game world from glTF: static scenery, collision, lights, spawn points, repeated props and, last, animated characters.

glTF is a source format here. yeschef reads it at build time, and the engine reads only the baked `.spnga`. So each feature belongs to one or more of these layers:

* `tools/yeschef/yeschef/src/import.rs`: read the feature.
* `tools/yeschef/format`: store it. A layout change needs an `ASSET_VERSION` bump and a new generated header.
* `sponge/src/render`, `assets/shaders/slang` and `game/src`: use it.

## Supported now

* [x] GLB, and glTF with external files or base64 data URIs
* [x] Node hierarchy, TRS and matrix. World transforms are baked into the vertices.
* [x] Triangle lists, with 8, 16 or 32 bit indices or none
* [x] Interleaved, normalized and sparse accessors, and `KHR_mesh_quantization`
* [x] `POSITION`, `NORMAL`, `TANGENT` and `TEXCOORD_0`. Missing normals and tangents are generated.
* [x] Metallic-roughness materials with all five core textures
* [x] `OPAQUE` and `MASK` alpha modes, and `doubleSided`
* [x] PNG and JPEG images, baked to BC7 or BC5 with mipmaps
* [x] `KHR_materials_clearcoat` (factors only) and `KHR_materials_diffuse_transmission`
* [x] `KHR_texture_transform` offset, rotation and scale
* [x] An error for a required extension that is not supported, except in the `KHR_materials_` family (see phase 1)

## Phase 1: Fix what imports wrong

These load today but give a wrong result, most of them with no message. The golden capture must not change. The helmet has an `emissiveFactor` of 1, so Phase 1 leaves it as it is. Sponza, the floor and the LOD test meshes use none of the other features.

* [x] Read `emissiveFactor` and multiply the emissive texture by it. A material with a factor and no texture does not glow today.
* [x] Read `KHR_materials_emissive_strength` into the same factor. Bloom already works on linear radiance.
* [x] Read `normalTexture.scale` and `occlusionTexture.strength`.
* [x] Flip the triangle winding when a node mirrors its mesh. The importer only warns.
* [x] List the supported `KHR_materials_` extensions by name in `supported()`. It accepts the whole family, so a file that requires `KHR_materials_transmission` loads and looks wrong.
* [x] Warn for each feature that is dropped: `BLEND`, a `texCoord` other than 0, a sampler that does not repeat, and primitives that are not triangle lists.

Put the three material factors in one `ASSET_VERSION` bump.

Done when: `EmissiveStrengthTest`, `CompareNormal` and `NegativeScaleTest` look right (scenes `gltfemissive`, `gltfnormal`, `gltfnegativescale`), and `render_check.py` matches `main`. `CompareAmbientOcclusion` is not in the repo: it is 4.8 MB and its materials use the default occlusion strength, so it does not exercise the new code. `render_check.py` fails the two `-backbuffer` checks on `main` as well (6 of 1728 values).

## Phase 2: World data

glTF has no collision, spawn points or triggers, so these need a convention. The importer draws every node that has a mesh, so a collision mesh would be visible today.

| Data        | Convention                                        |
|-------------|---------------------------------------------------|
| Collision   | A mesh node with a name that ends in `_col`       |
| Spawn point | An empty node with `extras: { "type": "spawn" }`   |
| Trigger     | An empty node with `extras: { "type": "trigger" }` |

* [x] Turn on the `names` and `extras` features of the `gltf` crate.
* [x] Bake `_col` meshes as positions and indices only, apart from the drawn meshes.
* [x] Bake a table of named points: type, name and world transform.
* [x] Use the spawn point for the camera start. The scene YAML wins when it sets a position.
* [x] Collide the camera with the baked mesh. `CollisionMesh` in `sponge/src/math` sweeps a sphere through a BVH of two sided triangles. The camera is a free-fly camera with no ground, so a sphere is enough. Jolt has a vcpkg port and is the fix when a walking character, slopes or moving colliders need ground contact.

LODs need no convention, because yeschef builds the cluster LOD hierarchy itself.

Done when: the camera starts at the spawn point and cannot walk through a wall.

## Phase 3: Lights

* [x] Read `KHR_lights_punctual` point and spot lights: color, intensity, range, cone angles and the node matrix. A directional light is skipped with a message.
* [x] Give each light its own range and falloff. `PointLightGPU` grew from 32 to 64 bytes, since the spot cone needs a direction and two numbers.
* [x] Add the lights to the clustered light list, in place of the seeded ellipse when a model has lights.
* [x] Add spot lights.

A directional light stays in the scene YAML, since a scene has one sun.

Units: the engine color of a glTF light is `color * intensity * candelaToColor`, with one constant in `game/src/scene/light.cpp`. Radiance falls off as `1 / d^2` and is windowed to zero at the range, as the existing lights are. A light with no range stops where it drops below `derivedRangeCutoff`, at most `maxDerivedRange` away. Lights from a scene file use the same model: `intensity` in candela and `range` in the YAML. `candelaToColor` was set by eye against `LightsPunctualLamp`. Scenes from other tools may need a per-scene multiplier, which a `lightScale` in the scene YAML would give.

Done when: `LightsPunctualLamp` (scene `gltflights`) and a spot and ranged point light test (scene `gltfspot`, from `tools/scripts/make_light_test.py`) look right. `PlaysetLightTest` is not in the repo: it is CC BY-NC-SA 4.0 and 16 MB. Its point light is 1500 cd, which `gltflights` covers.

## Phase 4: Instancing

Nodes that share a mesh each bake their own copy of its vertices. Scene objects with the same path share a model, but each one is drawn on its own. Foliage and props need better.

* [x] Store a mesh once, with a list of transforms, when several nodes use it.
* [x] Read `EXT_mesh_gpu_instancing` into the same list.
* [x] Draw the instances with instanced draws in the main, depth and shadow passes.
* [x] Choose the cluster LOD and cull per instance or per group of instances. Measure both. Instances are split into tiles of at most 64, and each tile is culled and cut on its own.

Done when: `SimpleInstancing` looks right, and a scene with 10,000 props has a before and after table from `capture_timing.txt`.

Debug build, 10,000 rocks (`instancedprops_objects` and `instancedprops`), `capture_timing.txt` p50. Tiles are groups of at most N instances, split on the longest side. 1 is per instance. "Group" is the whole grid as one tile.

| | 10,000 objects | group | tile 256 | tile 64 | tile 16 | tile 1 |
|---|---|---|---|---|---|---|
| CPU renderTask | 145 ms | 5.1 ms | 10.8 ms | 5.1 ms | 6.7 ms | 14.3 ms |
| GPU prepass per frame | 0.72 ms | 2.89 ms | 0.29 ms | 0.35 ms | 0.25 ms | 0.61 ms |
| GPU opaque per frame | 1.81 ms | 4.15 ms | 0.48 ms | 0.65 ms | 0.49 ms | 1.11 ms |

A group is never culled per instance and draws at the LOD of its nearest instance, so its GPU time is the highest. Tiles of 64 keep the CPU cost of the group and cut the GPU time by a factor of 7 to 8 against it. Per instance has the most draws, and costs more on both sides than 64. The numbers vary by a few tenths of a millisecond from run to run, and each column is one run.

An instanced scene object does not place its model collision, lights or points per instance.

## Phase 5: Materials

* [x] `COLOR_0`, which low-poly art often uses in place of textures. It adds 4 bytes to `PackedVertex`, which is now 32 bytes. A separate stream for the meshes that have it would save 0.77 MB on Sponza (192,493 vertices, 14% of its vertex buffer). The maze scene shows no GPU time difference between 28 and 32 bytes (3 runs each, within the noise), so the stream is not worth a second vertex binding. The color alpha is stored but not used.
* [x] `BLEND`: a sorted pass after the opaque one. Blended surfaces stay out of the depth prepass, cast no shadows and are not in probe or mirror renders. SSAO skips them. SSR and TAA see the surface behind them.
* [x] `KHR_materials_unlit`, for signs and stylized art.
* [x] `KHR_texture_transform` rotation.
* [x] Sampler wrap modes. An image used with two different wrap pairs is uploaded twice.

Done when: `VertexColorTest`, `AlphaBlendModeTest`, `UnlitTest`, `TextureTransformTest` and `TextureSettingsTest` look right.

## Phase 6: Animation

This is the largest phase. The renderer assumes that nothing moves: the previous model matrices are the current ones, the world bounds are computed once, and the shadow cascades are cached.

* [x] Node animation first, for doors and platforms: step, linear (slerp for rotations) and cubic spline. A node that a clip moves, or that has such a node above it, keeps its mesh in node space with one instance, its matrix at rest. The file holds the node table (parent and rest transform) and the clips, only for a model that has any.
* [x] Write per-frame model matrices and shadow invalidation. The depth prepass reads the matrices of the previous pose as well, so a node that moves inside a still object has its own velocity, and TAA needs no new pass. A pose that moved a matrix draws the shadow cascades and cubes again; a clip that ends stops it.

Node animation, as built:

* A scene object plays one clip, from the start of the scene: `animation: { clip: <name>, mode: loop | once }`. The object has a model of its own, so two objects of one file do not share a pose. An instanced object cannot animate.
* The bounds of a moving mesh are swept over every pose of every clip when the model loads (30 samples a second, 600 at most), not computed per frame. A door that opens is culled by the box of its whole swing. A moving mesh keeps LOD0.
* Collision, lights, named points and the reflection probe stay at the rest pose. A clip does not move them.
* A mesh that mirrors at rest (negative determinant) keeps its winding, but a scale that turns negative during a clip does not.
* The test model is `AnimationTest.gltf`, made for this repo: one cube per interpolation mode (step, linear, cubic spline, rotation, scale), a parent that turns its child, and a static cube. Its scene is `gltfanimation`. The pose of each cube matches the analytic curve to 1e-6 over one loop of the clip and the wrap into the next.
* [x] Skinning: `JOINTS_0`, `WEIGHTS_0` and inverse bind matrices. Skinned meshes keep LOD0 only, because the cluster bounds are static.
* [x] Morph targets: positions and normals, weights from the file or from a clip.

Done when: `InterpolationTest`, `SimpleSkin` and `Fox` play correctly, with no TAA ghosting and no stale shadows.

`InterpolationTest` is in (`--capture-scene=gltfinterpolation`). A scene object plays one clip, so it shows one of the nine clips. `SimpleSkin` and `Fox` are in (`--capture-scene=gltfsimpleskin` and `gltffox`).

Skinning, as built:

* A mesh node with a skin keeps its vertices as the file has them, because the joints place the mesh and the transform of its node is ignored. The mesh has one instance, the identity. The baker writes the node table for a file with skins, with or without clips, and one joint table for all the skins of the file: the node of each joint and its inverse bind matrix. Each vertex has four joint indices into that table and four weights as bytes that add up to 255. Weights are scaled to add up to 1 first.
* The joint matrices go in the instance buffer after the mesh matrices, so the previous pose and the velocity use the same offset as a moving mesh. The joints and weights of each vertex are in a buffer of their own (binding 16), read by vertex index. A model with no skin clears that binding.
* A skinned mesh keeps LOD0, and the baker builds no clusters for it. Its bounds are swept over every pose of every clip, from a box for each joint around the vertices it weighs.
* A scene object plays one clip. A skinned model with no `animation` stands in its rest pose.
* `JOINTS_1` and `WEIGHTS_1` are dropped with a message, so at most four joints move a vertex. A file has at most 65536 joints.
* A rotation key that is not unit length is normalized. `SimpleSkin` has keys of length 0.9998.
* The pose of every joint matches the reference to 1e-6 for `SimpleSkin`. `Fox` matches to 1e-5 of the largest element of each matrix, because its matrices reach several hundred.

Morph targets, as built:

* A mesh whose weights no clip drives is baked with them: the baker adds each target times its weight to the attributes, in node space, before the node places the vertices. The weights are those of the node, or else those of the mesh. Nodes that share a mesh share a draw only with the same weights. This costs nothing at run time. `MorphPrimitivesTest` is baked this way (`--capture-scene=gltfmorphprimitives`).
* A mesh whose node has a `weights` channel keeps its targets. The node is driven, so the mesh is in node space with one instance, and a skinned mesh keeps working: the targets move the vertex first, then the joints. Each vertex has an offset for the position and one for the normal per target, in a buffer of its own (binding 17), read by vertex index. A model with no targets clears that binding.
* The weights of a node are one matrix in the instance buffer after the joints, the first column of it, so the previous weights and the velocity use the same offset as a moving mesh. `include/morph.slang` adds the offsets, and the vertex shaders that include `skin.slang` include it too.
* A mesh with targets keeps LOD0 and has no clusters. Its bounds grow by the largest offset of each target times the largest weight a clip or the file gives it, on top of the sweep over the poses.
* At most 4 targets for a mesh. The baker keeps the offsets in its vertex, and the mesh optimizer takes vertices of 256 bytes at most. A weights channel for a mesh with more targets is dropped with a message, and the mesh is baked with the weights of the file. A character with a face rig needs the offsets out of the vertex, as a separate sparse stream. That is the change that would lift the limit.
* Tangent offsets are not kept for an animated mesh, and the message says so. The tangent stays as it is while the normal moves. A mesh whose weights no clip drives moves its tangents too.
* A primitive with no `NORMAL` gets flat normals. When the weights are baked they come from the morphed mesh. When a clip drives them they come from the base mesh, and the targets move no normal.
* The test model is `AnimatedMorphCube` (`--capture-scene=gltfmorphcube`). The weights match the reference to 1e-5, and the silhouette of the cube to 2 pixels, at three times of the clip.

## Not planned

* `KHR_texture_basisu`: textures are already baked to BC7 and BC5 in KTX2. Basis Universal would only make the source files smaller, and it would compress each texture twice.
* `EXT_meshopt_compression` and `KHR_draco_mesh_compression`: these also only make the source files smaller. If a downloaded asset needs one, take meshopt first, because the `meshopt` crate that yeschef uses has the decoders.
* Transmission, volume, sheen, iridescence and anisotropy: add one when an asset needs it.
* Points, lines, strips and fans: exporters write triangle lists.

## Testing

* The models named above are from [glTF Sample Assets](https://github.com/KhronosGroup/glTF-Sample-Assets). Check the license of each one before adding it, and mark it `debug: true` in the manifest.
* Add a unit test in `import.rs` for each importer change. Its tests already build small glTF files in memory.
* Run the [glTF Validator](https://github.com/KhronosGroup/glTF-Validator) on each new asset.
* Run `render_check.py` after each render change.

## Order

Phase 1 is first because the other phases need correct materials. Phases 2 to 5 do not depend on each other. Phase 6 is last because it changes the most.
