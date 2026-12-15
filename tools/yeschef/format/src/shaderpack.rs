//! Writing the shader pack, `shaders.spnga`.
//!
//! The file is every shader sorted by name, each as its name, a NUL byte, its
//! GLSL source and a NUL byte. Neither holds a NUL, so the file needs no
//! header, offsets or version.

use std::collections::BTreeMap;

/// Shader name to GLSL source.
pub type Sources = BTreeMap<String, String>;

/// The bytes of the pack. Fails when a name or a source holds a NUL byte.
pub fn write(sources: &Sources) -> Result<Vec<u8>, String> {
    let mut out = Vec::new();
    for (name, source) in sources {
        if name.contains('\0') || source.contains('\0') {
            return Err(format!("shader {name} holds a NUL byte"));
        }
        for text in [name, source] {
            out.extend_from_slice(text.as_bytes());
            out.push(0);
        }
    }
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn sample() -> Sources {
        Sources::from([
            ("b.frag".to_string(), "void main() {}\n".to_string()),
            ("a.vert".to_string(), "#version 450\n".to_string()),
            ("empty.comp".to_string(), String::new()),
        ])
    }

    #[test]
    fn the_layout_is_the_documented_one() {
        let bytes = write(&sample()).unwrap();
        assert_eq!(
            bytes,
            b"a.vert\0#version 450\n\0b.frag\0void main() {}\n\0empty.comp\0\0"
        );
    }

    #[test]
    fn a_nul_in_a_name_is_an_error() {
        let sources = Sources::from([("a\0b".to_string(), String::new())]);
        assert!(write(&sources).is_err());
    }
}
