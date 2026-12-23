//! Writing the shader pack, `shaders.spnga`.
//!
//! All numbers are little endian `u32`. The file is a header, then every
//! shader sorted by name:
//!
//! ```text
//! magic "SPSH" | version | count
//! count times: name length | name | GLSL length | GLSL | SPIR-V length | SPIR-V
//! ```
//!
//! Lengths are in bytes. The SPIR-V is whole words. The reader is
//! `sponge/src/asset/format/shaderpack.cpp`; change both together.

use std::collections::BTreeMap;

/// The first four bytes of the file.
pub const MAGIC: [u8; 4] = *b"SPSH";

/// Bump when the layout changes. 1 was the NUL-separated GLSL pack, which had
/// no header.
pub const SHADERPACK_VERSION: u32 = 2;

/// The two forms of one stage.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Stage {
    /// GLSL 450 text, for the OpenGL backend.
    pub glsl: String,
    /// SPIR-V 1.6, for the Vulkan backend.
    pub spirv: Vec<u8>,
}

/// Shader name to its code.
pub type Sources = BTreeMap<String, Stage>;

/// The bytes of the pack. Fails when a SPIR-V blob is not whole words, or a
/// length does not fit in a `u32`.
pub fn write(sources: &Sources) -> Result<Vec<u8>, String> {
    let mut out = Vec::new();
    out.extend_from_slice(&MAGIC);
    push_u32(&mut out, SHADERPACK_VERSION);
    push_u32(&mut out, length(sources.len(), "the shader count")?);
    for (name, stage) in sources {
        if stage.spirv.len() % 4 != 0 {
            return Err(format!("the SPIR-V of {name} is not whole words"));
        }
        for (what, bytes) in [
            ("name", name.as_bytes()),
            ("GLSL", stage.glsl.as_bytes()),
            ("SPIR-V", stage.spirv.as_slice()),
        ] {
            push_u32(
                &mut out,
                length(bytes.len(), &format!("the {what} of {name}"))?,
            );
            out.extend_from_slice(bytes);
        }
    }
    Ok(out)
}

fn push_u32(out: &mut Vec<u8>, value: u32) {
    out.extend_from_slice(&value.to_le_bytes());
}

fn length(len: usize, what: &str) -> Result<u32, String> {
    u32::try_from(len).map_err(|_| format!("{what} is too long"))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn stage(glsl: &str, spirv: &[u8]) -> Stage {
        Stage {
            glsl: glsl.to_string(),
            spirv: spirv.to_vec(),
        }
    }

    fn sample() -> Sources {
        Sources::from([
            (
                "b.frag".to_string(),
                stage("void main() {}\n", &[3, 2, 35, 7]),
            ),
            ("a.vert".to_string(), stage("#version 450\n", &[])),
        ])
    }

    #[test]
    fn the_layout_is_the_documented_one() {
        let bytes = write(&sample()).unwrap();
        let mut expected = Vec::new();
        expected.extend_from_slice(b"SPSH");
        expected.extend_from_slice(&[2, 0, 0, 0, 2, 0, 0, 0]);
        expected.extend_from_slice(&[6, 0, 0, 0]);
        expected.extend_from_slice(b"a.vert");
        expected.extend_from_slice(&[13, 0, 0, 0]);
        expected.extend_from_slice(b"#version 450\n");
        expected.extend_from_slice(&[0, 0, 0, 0]);
        expected.extend_from_slice(&[6, 0, 0, 0]);
        expected.extend_from_slice(b"b.frag");
        expected.extend_from_slice(&[15, 0, 0, 0]);
        expected.extend_from_slice(b"void main() {}\n");
        expected.extend_from_slice(&[4, 0, 0, 0, 3, 2, 35, 7]);
        assert_eq!(bytes, expected);
    }

    #[test]
    fn spirv_that_is_not_whole_words_is_an_error() {
        let sources = Sources::from([("a".to_string(), stage("", &[1, 2, 3]))]);
        assert!(write(&sources).is_err());
    }

    #[test]
    fn text_and_code_may_hold_nul_bytes() {
        let sources = Sources::from([("a".to_string(), stage("x\0y", &[0, 0, 0, 0]))]);
        assert!(write(&sources).is_ok());
    }
}
