//! Radiance `.hdr` (RGBE) environment images, baked to half float KTX2.
//!
//! The image is not block compressed, because a block codec cannot hold HDR
//! radiance and a probe reads one level only.

use anyhow::{Context, Result, anyhow, bail};
use std::path::Path;
use yeschef_format::ktx2::{self, Format};
use zune_core::bytestream::ZCursor;
use zune_hdr::HdrDecoder;

const HALF_MAX: f32 = 65504.0;

/// Float to IEEE half, rounding toward zero. Radiance values are positive and
/// the image is a light source, so the lost low bit does not matter. Values
/// past the half range clamp to its maximum.
fn to_half(value: f32) -> u16 {
    let bits = value.clamp(0.0, HALF_MAX).to_bits();
    let exponent = ((bits >> 23) & 0xFF) as i32 - 127 + 15;
    if exponent <= 0 {
        return 0; // below the smallest half: a black texel is close enough
    }
    ((exponent << 10) | ((bits >> 13) & 0x3FF) as i32) as u16
}

/// Reads a Radiance image and returns it as a KTX2 file of half float RGBA
/// with one level.
pub fn bake(bytes: &[u8]) -> Result<(Vec<u8>, u32, u32)> {
    let mut decoder = HdrDecoder::new(ZCursor::new(bytes));
    let rgb = decoder.decode().map_err(|error| anyhow!("{error:?}"))?;
    let (width, height) = decoder.dimensions().context("no image size")?;

    let one = to_half(1.0).to_le_bytes();
    let mut out = Vec::with_capacity(width * height * 4 * 2);
    for texel in rgb.as_chunks::<3>().0 {
        for &channel in texel {
            out.extend_from_slice(&to_half(channel).to_le_bytes());
        }
        out.extend_from_slice(&one);
    }

    let (width, height) = (u32::try_from(width)?, u32::try_from(height)?);
    let file = ktx2::write(Format::R16G16B16A16Sfloat, width, height, &[out], &[]);
    Ok((file, width, height))
}

pub fn convert(from: &Path, to: &Path) -> Result<()> {
    let bytes =
        std::fs::read(from).with_context(|| format!("unable to read {}", from.display()))?;
    if bytes.is_empty() {
        bail!("unable to read {}", from.display());
    }
    let (file, width, height) = bake(&bytes).with_context(|| from.display().to_string())?;
    std::fs::write(to, file).with_context(|| format!("unable to write {}", to.display()))?;
    crate::progress::say!(
        "{} ({width}x{height} RGBE) -> half float",
        crate::progress::display(from)
    );
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    const HEADER: &[u8] = b"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n";

    fn image(resolution: &str, pixels: &[u8]) -> Vec<u8> {
        [HEADER, resolution.as_bytes(), b"\n", pixels].concat()
    }

    fn texels(file: &[u8]) -> Vec<u16> {
        let image = ktx2::read(file).unwrap();
        image.levels[0]
            .as_chunks::<2>()
            .0
            .iter()
            .map(|b| u16::from_le_bytes([b[0], b[1]]))
            .collect()
    }

    #[test]
    fn halves_round_toward_zero_and_clamp() {
        assert_eq!(to_half(1.0), 0x3C00);
        assert_eq!(to_half(0.5), 0x3800);
        assert_eq!(to_half(0.0), 0);
        assert_eq!(to_half(1e-9), 0, "below the smallest half is black");
        assert_eq!(to_half(1e9), 0x7BFF, "past the range clamps to the maximum");
        assert_eq!(
            to_half(1.0 + 1.0 / 2048.0),
            0x3C00,
            "the low bit is dropped"
        );
    }

    #[test]
    fn flat_pixels_decode() {
        // 128 / 256 * 2^(129 - 128) = 1.0; exponent 0 is black.
        let file = bake(&image("-Y 1 +X 2", &[128, 64, 0, 129, 255, 255, 255, 0])).unwrap();
        assert_eq!((file.1, file.2), (2, 1));
        assert_eq!(
            texels(&file.0),
            [0x3C00, 0x3800, 0, 0x3C00, 0, 0, 0, 0x3C00]
        );
    }

    #[test]
    fn run_length_scanlines_decode() {
        // Width 8: 2, 2, 0, 8, then each channel as one run of 8 (128 + 8).
        let mut pixels = vec![2, 2, 0, 8];
        for value in [128u8, 128, 128, 129] {
            pixels.extend_from_slice(&[136, value]);
        }
        let file = bake(&image("-Y 1 +X 8", &pixels)).unwrap();
        let texels = texels(&file.0);
        assert_eq!(texels.len(), 32);
        assert!(
            texels
                .chunks(4)
                .all(|t| t == [0x3C00, 0x3C00, 0x3C00, 0x3C00])
        );
    }

    #[test]
    fn bad_images_are_errors() {
        for (name, bytes) in [
            ("not radiance", b"P6\n1 1\n255\n".to_vec()),
            ("bottom up", image("+Y 1 +X 1", &[0; 4])),
            ("zero width", image("-Y 1 +X 0", &[])),
            ("truncated", image("-Y 2 +X 2", &[0; 8])),
            ("bad run", image("-Y 1 +X 8", &[2, 2, 0, 8, 0])),
        ] {
            assert!(bake(&bytes).is_err(), "{name}");
        }
    }
}
