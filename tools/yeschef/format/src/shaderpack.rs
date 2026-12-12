//! Reading and writing the shader pack, `shaders.spnga`.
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

/// The shaders in a pack.
pub fn read(bytes: &[u8]) -> Result<Sources, String> {
    let Some(body) = bytes.strip_suffix(&[0]) else {
        return if bytes.is_empty() {
            Ok(Sources::new())
        } else {
            Err("the shader pack is truncated".into())
        };
    };
    let parts: Vec<&[u8]> = body.split(|&byte| byte == 0).collect();
    if !parts.len().is_multiple_of(2) {
        return Err("the shader pack is truncated".into());
    }
    parts
        .as_chunks::<2>()
        .0
        .iter()
        .map(|pair| {
            let text = |part: &[u8]| {
                String::from_utf8(part.to_vec()).map_err(|_| "a shader is not UTF-8".to_string())
            };
            Ok((text(pair[0])?, text(pair[1])?))
        })
        .collect()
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
    fn a_pack_reads_back() {
        let sources = sample();
        assert_eq!(read(&write(&sources).unwrap()).unwrap(), sources);
        assert!(read(&write(&Sources::new()).unwrap()).unwrap().is_empty());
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
    fn a_bad_pack_is_an_error_not_a_panic() {
        let good = write(&sample()).unwrap();
        assert!(read(&good[..good.len() - 1]).is_err(), "no closing NUL");
        assert!(read(b"name\0").is_err(), "a name with no source");
        assert!(read(&[0xFF, 0, 0]).is_err(), "a name that is not UTF-8");
        let sources = Sources::from([("a\0b".to_string(), String::new())]);
        assert!(write(&sources).is_err(), "a NUL in a name");
    }
}
