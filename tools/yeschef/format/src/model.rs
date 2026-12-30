//! Writing the model container, `.spnga`.
//!
//! Layout: the header, the mesh entries, the texture entries, the point and
//! light entries, the node, animation, channel and joint entries, then the collision
//! and the key times and values of the channels, then each mesh's
//! vertices, indices and clusters, then the textures. Every blob starts on a
//! 16 byte boundary, so a reader can view the buffer in place. Offsets count
//! from the start of the file. The structs are written as they sit in memory,
//! which is little endian on every platform the engine runs on.

use crate::{
    ANIMATION_NAME_BYTES, ASSET_MAGIC, ASSET_VERSION, AnimationEntry, AssetHeader, ChannelEntry,
    ClusterBounds, JointEntry, LightEntry, MeshCluster, MeshEntry, MorphDelta, NodeEntry,
    PackedVertex, PointEntry, SkinVertex, TextureEntry,
};

const BLOB_ALIGNMENT: usize = 16;

/// One mesh to write. `entry` carries the material fields and the texture
/// ids; the writer fills in the offsets and counts.
pub struct Mesh<'a> {
    pub vertices: &'a [PackedVertex],
    pub indices: &'a [u32],
    /// Empty means one LOD0 cluster over all of `indices`.
    pub clusters: &'a [MeshCluster],
    /// Column major model matrices. Empty means the vertices are already in
    /// world space.
    pub instances: &'a [[f32; 16]],
    /// One per vertex, or empty for a mesh no joint moves.
    pub skin: &'a [SkinVertex],
    /// `entry.morph_target_count` for each vertex, or empty for a mesh no
    /// channel gives weights.
    pub morph: &'a [MorphDelta],
    pub entry: MeshEntry,
}

/// One channel to write. `entry` carries the node, the path and the
/// interpolation; the writer fills in the key count and the offsets.
pub struct Channel<'a> {
    pub entry: ChannelEntry,
    pub times: &'a [f32],
    pub values: &'a [f32],
}

/// One clip to write. The writer fills in `first_channel` and `channel_count`.
pub struct Animation<'a> {
    pub name: [u8; ANIMATION_NAME_BYTES],
    pub duration: f32,
    pub channels: &'a [Channel<'a>],
}

/// What a model has besides meshes: a triangle list for collision, in world
/// space, its named points and its lights, its nodes and animation clips, and
/// the joints of its skins.
#[derive(Default)]
pub struct World<'a> {
    pub collision_positions: &'a [[f32; 3]],
    pub collision_indices: &'a [u32],
    pub points: &'a [PointEntry],
    pub lights: &'a [LightEntry],
    pub nodes: &'a [NodeEntry],
    pub animations: &'a [Animation<'a>],
    pub joints: &'a [JointEntry],
}

fn align(out: &mut Vec<u8>) {
    out.resize(out.len().next_multiple_of(BLOB_ALIGNMENT), 0);
}

/// Appends a blob on a new boundary and returns its offset.
fn blob(out: &mut Vec<u8>, bytes: &[u8]) -> Result<u32, String> {
    align(out);
    let offset = u32::try_from(out.len()).map_err(|_| "the model passes 4 GiB")?;
    out.extend_from_slice(bytes);
    Ok(offset)
}

/// The bytes of the container. `textures` are whole KTX2 files, and the
/// `texture_index` of each entry points into them. Fails when the file would
/// exceed 4 GiB, which the 32 bit offsets cannot address.
pub fn write(meshes: &[Mesh], textures: &[&[u8]], world: &World) -> Result<Vec<u8>, String> {
    let count = |len: usize| u32::try_from(len).map_err(|_| "a table is too large");
    let channel_total: usize = world
        .animations
        .iter()
        .map(|animation| animation.channels.len())
        .sum();
    let mut header = AssetHeader {
        magic: ASSET_MAGIC.to_le_bytes(),
        version: ASSET_VERSION,
        vertex_size: size_of::<PackedVertex>() as u32,
        mesh_count: u32::try_from(meshes.len()).map_err(|_| "too many meshes")?,
        texture_count: u32::try_from(textures.len()).map_err(|_| "too many textures")?,
        point_count: count(world.points.len())?,
        light_count: count(world.lights.len())?,
        collision_vertex_count: count(world.collision_positions.len())?,
        collision_index_count: count(world.collision_indices.len())?,
        node_count: count(world.nodes.len())?,
        animation_count: count(world.animations.len())?,
        channel_count: count(channel_total)?,
        joint_count: count(world.joints.len())?,
        ..AssetHeader::default()
    };
    let tables = size_of::<AssetHeader>()
        + size_of::<MeshEntry>() * meshes.len()
        + size_of::<TextureEntry>() * textures.len()
        + size_of_val(world.points)
        + size_of_val(world.lights)
        + size_of_val(world.nodes)
        + size_of::<AnimationEntry>() * world.animations.len()
        + size_of::<ChannelEntry>() * channel_total
        + size_of_val(world.joints);
    let mut out = vec![0u8; tables];
    header.collision_vertex_offset =
        blob(&mut out, bytemuck::cast_slice(world.collision_positions))?;
    header.collision_index_offset = blob(&mut out, bytemuck::cast_slice(world.collision_indices))?;
    out[..size_of::<AssetHeader>()].copy_from_slice(bytemuck::bytes_of(&header));

    let mut animation_entries = Vec::with_capacity(world.animations.len());
    let mut channel_entries = Vec::with_capacity(channel_total);
    for animation in world.animations {
        animation_entries.push(AnimationEntry {
            name: animation.name,
            duration: animation.duration,
            first_channel: count(channel_entries.len())?,
            channel_count: count(animation.channels.len())?,
        });
        for channel in animation.channels {
            channel_entries.push(ChannelEntry {
                key_count: count(channel.times.len())?,
                times_offset: blob(&mut out, bytemuck::cast_slice(channel.times))?,
                values_offset: blob(&mut out, bytemuck::cast_slice(channel.values))?,
                ..channel.entry
            });
        }
    }

    let mut mesh_entries = Vec::with_capacity(meshes.len());
    for mesh in meshes {
        let count = |len: usize| u32::try_from(len).map_err(|_| "a mesh is too large");
        let whole = [MeshCluster {
            first_index: 0,
            index_count: count(mesh.indices.len())?,
            depth: 0,
            bounds: ClusterBounds::default(),
            parent: ClusterBounds {
                error: f32::MAX,
                ..ClusterBounds::default()
            },
        }];
        let clusters = if mesh.clusters.is_empty() {
            &whole[..]
        } else {
            mesh.clusters
        };
        mesh_entries.push(MeshEntry {
            vertex_offset: blob(&mut out, bytemuck::cast_slice(mesh.vertices))?,
            vertex_count: count(mesh.vertices.len())?,
            index_offset: blob(&mut out, bytemuck::cast_slice(mesh.indices))?,
            index_count: count(mesh.indices.len())?,
            cluster_offset: blob(&mut out, bytemuck::cast_slice(clusters))?,
            cluster_count: count(clusters.len())?,
            instance_offset: if mesh.instances.is_empty() {
                0
            } else {
                blob(&mut out, bytemuck::cast_slice(mesh.instances))?
            },
            instance_count: count(mesh.instances.len())?,
            skin_offset: if mesh.skin.is_empty() {
                0
            } else {
                blob(&mut out, bytemuck::cast_slice(mesh.skin))?
            },
            morph_offset: if mesh.morph.is_empty() {
                0
            } else {
                blob(&mut out, bytemuck::cast_slice(mesh.morph))?
            },
            ..mesh.entry
        });
    }
    let mut texture_entries = Vec::with_capacity(textures.len());
    for texture in textures {
        texture_entries.push(TextureEntry {
            offset: blob(&mut out, texture)?,
            size: u32::try_from(texture.len()).map_err(|_| "a texture is too large")?,
        });
    }

    let meshes_at = size_of::<AssetHeader>();
    let textures_at = meshes_at + size_of::<MeshEntry>() * meshes.len();
    out[meshes_at..textures_at].copy_from_slice(bytemuck::cast_slice(&mesh_entries));
    let points_at = textures_at + size_of::<TextureEntry>() * textures.len();
    out[textures_at..points_at].copy_from_slice(bytemuck::cast_slice(&texture_entries));
    let lights_at = points_at + size_of_val(world.points);
    out[points_at..lights_at].copy_from_slice(bytemuck::cast_slice(world.points));
    let nodes_at = lights_at + size_of_val(world.lights);
    out[lights_at..nodes_at].copy_from_slice(bytemuck::cast_slice(world.lights));
    let animations_at = nodes_at + size_of_val(world.nodes);
    out[nodes_at..animations_at].copy_from_slice(bytemuck::cast_slice(world.nodes));
    let channels_at = animations_at + size_of::<AnimationEntry>() * animation_entries.len();
    out[animations_at..channels_at].copy_from_slice(bytemuck::cast_slice(&animation_entries));
    let joints_at = channels_at + size_of::<ChannelEntry>() * channel_entries.len();
    out[channels_at..joints_at].copy_from_slice(bytemuck::cast_slice(&channel_entries));
    out[joints_at..tables].copy_from_slice(bytemuck::cast_slice(world.joints));
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn vertex(x: f32) -> PackedVertex {
        PackedVertex {
            position: [x, 0.0, 0.0],
            ..PackedVertex::default()
        }
    }

    #[test]
    fn collision_and_points_are_stored() {
        let positions = [[0.0, 0.0, 0.0], [1.0, 0.0, 0.0], [0.0, 1.0, 0.0]];
        let indices = [0u32, 1, 2];
        let mut name = [0u8; crate::POINT_NAME_BYTES];
        name[..5].copy_from_slice(b"start");
        let point = PointEntry {
            kind: crate::POINT_SPAWN,
            name,
            world: [2.0; 16],
        };
        let world = World {
            collision_positions: &positions,
            collision_indices: &indices,
            points: &[point],
            ..World::default()
        };
        let bytes = write(&[], &[], &world).unwrap();

        let header: AssetHeader = bytemuck::pod_read_unaligned(&bytes[..size_of::<AssetHeader>()]);
        assert_eq!(header.point_count, 1);
        assert_eq!(header.collision_vertex_count, 3);
        assert_eq!(header.collision_index_count, 3);
        let at = header.collision_vertex_offset as usize;
        assert_eq!(at % 16, 0);
        assert_eq!(
            &bytes[at..at + size_of_val(&positions)],
            bytemuck::cast_slice::<[f32; 3], u8>(&positions)
        );
        let at = header.collision_index_offset as usize;
        assert_eq!(
            &bytes[at..at + size_of_val(&indices)],
            bytemuck::cast_slice::<u32, u8>(&indices)
        );
        let at = size_of::<AssetHeader>();
        let read: PointEntry =
            bytemuck::pod_read_unaligned(&bytes[at..at + size_of::<PointEntry>()]);
        assert_eq!(read, point);
    }

    #[test]
    fn nodes_and_animations_are_stored() {
        let nodes = [
            NodeEntry {
                parent: -1,
                translation: [1.0, 2.0, 3.0],
                rotation: [0.0, 0.0, 0.0, 1.0],
                scale: [1.0; 3],
            },
            NodeEntry {
                parent: 0,
                ..NodeEntry::default()
            },
        ];
        let times = [0.0f32, 1.0, 2.0];
        let values = [0.0f32, 0.0, 0.0, 1.0, 0.0, 0.0, 2.0, 0.0, 0.0];
        let mut name = [0u8; ANIMATION_NAME_BYTES];
        name[..4].copy_from_slice(b"open");
        let channel = |node| Channel {
            entry: ChannelEntry {
                node,
                path: crate::CHANNEL_TRANSLATION,
                interpolation: crate::INTERPOLATION_LINEAR,
                width: 3,
                ..ChannelEntry::default()
            },
            times: &times,
            values: &values,
        };
        let channels = [channel(0), channel(1)];
        let animations = [Animation {
            name,
            duration: 2.0,
            channels: &channels,
        }];
        let world = World {
            nodes: &nodes,
            animations: &animations,
            ..World::default()
        };
        let bytes = write(&[], &[], &world).unwrap();

        let header: AssetHeader = bytemuck::pod_read_unaligned(&bytes[..size_of::<AssetHeader>()]);
        assert_eq!(
            (
                header.node_count,
                header.animation_count,
                header.channel_count
            ),
            (2, 1, 2)
        );
        let nodes_at = size_of::<AssetHeader>();
        let read_node: NodeEntry =
            bytemuck::pod_read_unaligned(&bytes[nodes_at..nodes_at + size_of::<NodeEntry>()]);
        assert_eq!(read_node, nodes[0]);

        let animations_at = nodes_at + size_of_val(&nodes);
        let clip: AnimationEntry = bytemuck::pod_read_unaligned(
            &bytes[animations_at..animations_at + size_of::<AnimationEntry>()],
        );
        assert_eq!(clip.name, name);
        assert_eq!(
            (clip.duration, clip.first_channel, clip.channel_count),
            (2.0, 0, 2)
        );

        let channels_at = animations_at + size_of::<AnimationEntry>();
        let second: ChannelEntry = bytemuck::pod_read_unaligned(
            &bytes[channels_at + size_of::<ChannelEntry>()..][..size_of::<ChannelEntry>()],
        );
        assert_eq!((second.node, second.key_count), (1, 3));
        for offset in [second.times_offset, second.values_offset] {
            assert_eq!(offset % 16, 0);
        }
        let at = second.values_offset as usize;
        assert_eq!(
            &bytes[at..at + size_of_val(&values)],
            bytemuck::cast_slice::<f32, u8>(&values)
        );
    }

    #[test]
    fn tables_blobs_and_default_cluster() {
        let vertices = [vertex(1.0), vertex(2.0), vertex(3.0)];
        let indices = [0u32, 1, 2];
        let texture = b"KTX 11";
        let mesh = Mesh {
            vertices: &vertices,
            indices: &indices,
            clusters: &[],
            instances: &[],
            skin: &[],
            morph: &[],
            entry: MeshEntry {
                texture_index: [0, -1, -1, -1, -1, -1],
                roughness_factor: 0.25,
                ..MeshEntry::default()
            },
        };
        let bytes = write(&[mesh], &[texture], &World::default()).unwrap();

        let header: AssetHeader = bytemuck::pod_read_unaligned(&bytes[..size_of::<AssetHeader>()]);
        assert_eq!(header.magic, ASSET_MAGIC.to_le_bytes());
        assert_eq!((header.mesh_count, header.texture_count), (1, 1));
        let at = size_of::<AssetHeader>();
        let entry: MeshEntry =
            bytemuck::pod_read_unaligned(&bytes[at..at + size_of::<MeshEntry>()]);
        assert_eq!(entry.roughness_factor, 0.25);
        assert_eq!(entry.cluster_count, 1);
        for offset in [
            entry.vertex_offset,
            entry.index_offset,
            entry.cluster_offset,
        ] {
            assert_eq!(offset % 16, 0);
        }

        let at = entry.index_offset as usize;
        assert_eq!(
            &bytes[at..at + size_of_val(&indices)],
            bytemuck::cast_slice::<u32, u8>(&indices)
        );

        let at = entry.vertex_offset as usize + size_of::<PackedVertex>();
        let second: PackedVertex =
            bytemuck::pod_read_unaligned(&bytes[at..at + size_of::<PackedVertex>()]);
        assert_eq!(second, vertices[1]);

        let at = entry.cluster_offset as usize;
        let cluster: MeshCluster =
            bytemuck::pod_read_unaligned(&bytes[at..at + size_of::<MeshCluster>()]);
        assert_eq!(
            (cluster.first_index, cluster.index_count, cluster.depth),
            (0, 3, 0)
        );
        assert_eq!(cluster.parent.error, f32::MAX);

        let at = size_of::<AssetHeader>() + size_of::<MeshEntry>();
        let entry: TextureEntry =
            bytemuck::pod_read_unaligned(&bytes[at..at + size_of::<TextureEntry>()]);
        assert_eq!(entry.offset % 16, 0);
        assert_eq!(
            &bytes[entry.offset as usize..][..entry.size as usize],
            texture
        );
    }

    #[test]
    fn morph_deltas_are_stored() {
        let vertices = [vertex(1.0), vertex(2.0)];
        let indices = [0u32, 1, 0];
        let morph = [
            MorphDelta {
                position: [1.0, 2.0, 3.0],
                normal: [0.0, 1.0, 0.0],
            },
            MorphDelta::default(),
            MorphDelta::default(),
            MorphDelta {
                position: [4.0, 5.0, 6.0],
                normal: [1.0, 0.0, 0.0],
            },
        ];
        let mesh = Mesh {
            vertices: &vertices,
            indices: &indices,
            clusters: &[],
            instances: &[],
            skin: &[],
            morph: &morph,
            entry: MeshEntry {
                morph_target_count: 2,
                morph_node: 3,
                ..MeshEntry::default()
            },
        };
        let bytes = write(&[mesh], &[], &World::default()).unwrap();

        let at = size_of::<AssetHeader>();
        let entry: MeshEntry = bytemuck::pod_read_unaligned(&bytes[at..][..size_of::<MeshEntry>()]);
        assert_ne!(entry.morph_offset, 0);
        assert_eq!(entry.morph_offset % 16, 0);
        assert_eq!(entry.morph_target_count, 2);
        assert_eq!(entry.morph_node, 3);
        let read: Vec<MorphDelta> = (0..morph.len())
            .map(|i| {
                let at = entry.morph_offset as usize + i * size_of::<MorphDelta>();
                bytemuck::pod_read_unaligned(&bytes[at..][..size_of::<MorphDelta>()])
            })
            .collect();
        assert_eq!(read, morph);
    }

    #[test]
    fn skin_vertices_and_joints_are_stored() {
        let vertices = [vertex(1.0), vertex(2.0)];
        let indices = [0u32, 1, 0];
        let skin = [
            SkinVertex {
                joints: [1, 2, 0, 0],
                weights: 0x0000_80FF,
            },
            SkinVertex::default(),
        ];
        let mesh = Mesh {
            vertices: &vertices,
            indices: &indices,
            clusters: &[],
            instances: &[],
            skin: &skin,
            morph: &[],
            entry: MeshEntry::default(),
        };
        let joints = [
            JointEntry {
                node: 4,
                inverse_bind: [1.0; 16],
            },
            JointEntry {
                node: 5,
                inverse_bind: [2.0; 16],
            },
        ];
        let world = World {
            joints: &joints,
            ..World::default()
        };
        let bytes = write(&[mesh], &[], &world).unwrap();

        let header: AssetHeader = bytemuck::pod_read_unaligned(&bytes[..size_of::<AssetHeader>()]);
        assert_eq!(header.joint_count, 2);
        let at = size_of::<AssetHeader>() + size_of::<MeshEntry>();
        let second: JointEntry = bytemuck::pod_read_unaligned(
            &bytes[at + size_of::<JointEntry>()..][..size_of::<JointEntry>()],
        );
        assert_eq!(second, joints[1]);

        let entry: MeshEntry = bytemuck::pod_read_unaligned(
            &bytes[size_of::<AssetHeader>()..][..size_of::<MeshEntry>()],
        );
        assert_ne!(entry.skin_offset, 0);
        assert_eq!(entry.skin_offset % 16, 0);
        let read: SkinVertex = bytemuck::pod_read_unaligned(
            &bytes[entry.skin_offset as usize..][..size_of::<SkinVertex>()],
        );
        assert_eq!(read, skin[0]);
    }
}
