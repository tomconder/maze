//! Mip level filtering for RGBA8 textures.

// The chunk sizes are constants, but the coverage code below reads better
// with plain iterators over texels.
#![allow(clippy::chunks_exact_to_as_chunks)]

use fast_image_resize::images::Image;
use fast_image_resize::{
    FilterType, PixelType, ResizeAlg, ResizeOptions, Resizer, create_srgb_mapper,
};

const CHANNELS: usize = 4;

/// Below this 16 bit alpha, one level of an 8 bit alpha, dividing the
/// weighted color by alpha is rounding noise, so the plain color is used.
const MIN_ALPHA: u16 = 257;

/// How the channels of a mip level are averaged.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum MipSpace {
    /// sRGB color: filtered in linear light and weighted by alpha, so
    /// transparent texels add no color. Alpha is filtered as it is.
    Srgb,
    /// Every channel is data, alpha included, with no decode and no weighting.
    Linear,
}

fn resize(src: &Image, dst: &mut Image, weight_by_alpha: bool) {
    // Mitchell-Netravali, B = C = 1/3, stretched to the scale ratio.
    let options = ResizeOptions::new()
        .resize_alg(ResizeAlg::Convolution(FilterType::Mitchell))
        .use_alpha(weight_by_alpha);
    Resizer::new()
        .resize(src, dst, &options)
        .expect("the images have the same pixel type");
}

/// Halves an RGBA8 image to `max(width / 2, 1)` by `max(height / 2, 1)`.
pub fn halve_mip(pixels: &[u8], width: u32, height: u32, space: MipSpace) -> Vec<u8> {
    assert_eq!(pixels.len(), width as usize * height as usize * CHANNELS);
    let (dst_width, dst_height) = ((width / 2).max(1), (height / 2).max(1));
    let src = Image::from_vec_u8(width, height, pixels.to_vec(), PixelType::U8x4)
        .expect("the buffer matches the size");

    if space == MipSpace::Linear {
        let mut dst = Image::new(dst_width, dst_height, PixelType::U8x4);
        resize(&src, &mut dst, false);
        return dst.into_vec();
    }

    // Color is filtered in linear light, in 16 bits so the darks keep their
    // steps.
    let mapper = create_srgb_mapper();
    let mut linear = Image::new(width, height, PixelType::U16x4);
    mapper.forward_map(&src, &mut linear).expect("same size");
    let mut mip = Image::new(dst_width, dst_height, PixelType::U16x4);
    if pixels
        .as_chunks::<CHANNELS>()
        .0
        .iter()
        .any(|texel| texel[3] != 255)
    {
        resize(&linear, &mut mip, true);
        // The engine draws albedo without alpha, so a texel with no alpha left
        // keeps the plain average, which would otherwise turn foliage cards
        // black.
        let mut plain = Image::new(dst_width, dst_height, PixelType::U16x4);
        resize(&linear, &mut plain, false);
        for (texel, plain) in mip
            .buffer_mut()
            .as_chunks_mut::<{ CHANNELS * 2 }>()
            .0
            .iter_mut()
            .zip(plain.buffer().as_chunks::<{ CHANNELS * 2 }>().0)
        {
            if u16::from_ne_bytes([texel[6], texel[7]]) < MIN_ALPHA {
                texel[..6].copy_from_slice(&plain[..6]);
            }
        }
    } else {
        resize(&linear, &mut mip, false);
    }
    let mut dst = Image::new(dst_width, dst_height, PixelType::U8x4);
    mapper.backward_map(&mip, &mut dst).expect("same size");
    dst.into_vec()
}

// The alpha test of a glTF MASK material keeps a texel when alpha >= cutoff.
// Averaging thins a mip's alpha, so fewer texels pass at each level and the
// foliage fades away with distance. The two functions below keep the share of
// passing texels the same at every level.
//
// `threshold` is the cutoff as an 8 bit alpha value, 1 to 255: the smallest
// stored alpha that passes.

/// Fraction of texels, 0 to 1, that pass the alpha test.
pub fn alpha_coverage(pixels: &[u8], threshold: u8) -> f64 {
    let texels = pixels.len() / CHANNELS;
    if texels == 0 {
        return 0.0;
    }
    let passing = pixels
        .chunks_exact(CHANNELS)
        .filter(|texel| texel[3] >= threshold)
        .count();
    passing as f64 / texels as f64
}

/// Scales the alpha of a mip so that the fraction passing the test is as close
/// to `target` as 8 bits allow, never below it. Color is left alone. Does
/// nothing when `target` is 0 or 1: nothing, or everything, passes at every
/// scale.
pub fn scale_alpha_coverage(pixels: &mut [u8], threshold: u8, target: f64) {
    let texels = pixels.len() / CHANNELS;
    if texels == 0 || target <= 0.0 || target >= 1.0 {
        return;
    }

    let mut histogram = [0usize; 256];
    for texel in pixels.chunks_exact(CHANNELS) {
        histogram[usize::from(texel[3])] += 1;
    }

    // The largest alpha that, taken as the new cutoff, still leaves enough
    // texels passing. Scaling it up to the real threshold does the same to
    // every alpha.
    let need = (target * texels as f64).ceil() as usize;
    let mut passing = 0;
    let mut t = 255;
    while t > 1 {
        passing += histogram[t];
        if passing >= need {
            break;
        }
        t -= 1;
    }
    let scale = f64::from(threshold) / t as f64;
    for texel in pixels.chunks_exact_mut(CHANNELS) {
        texel[3] = (f64::from(texel[3]) * scale).round().min(255.0) as u8;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn solid(width: u32, height: u32, texel: [u8; 4]) -> Vec<u8> {
        texel.repeat((width * height) as usize)
    }

    #[test]
    fn sizes_halve_and_stop_at_one() {
        for (w, h, dw, dh) in [(8, 8, 4, 4), (7, 5, 3, 2), (4, 1, 2, 1), (1, 1, 1, 1)] {
            let out = halve_mip(&solid(w, h, [10, 20, 30, 255]), w, h, MipSpace::Linear);
            assert_eq!(out.len(), (dw * dh * 4) as usize, "{w}x{h}");
        }
    }

    #[test]
    fn a_flat_color_stays_flat() {
        for space in [MipSpace::Srgb, MipSpace::Linear] {
            let out = halve_mip(&solid(16, 16, [200, 100, 50, 255]), 16, 16, space);
            for texel in out.chunks_exact(4) {
                assert_eq!(texel, [200, 100, 50, 255], "{space:?}");
            }
        }
    }

    #[test]
    fn srgb_averages_in_linear_light() {
        // Black and white average to a mid gray in linear light, which is
        // much brighter once encoded than the plain byte average.
        let mut pixels = Vec::new();
        for x in 0..4 {
            pixels.extend_from_slice(if x % 2 == 0 {
                &[0, 0, 0, 255]
            } else {
                &[255, 255, 255, 255]
            });
        }
        let srgb = halve_mip(&pixels, 4, 1, MipSpace::Srgb);
        let linear = halve_mip(&pixels, 4, 1, MipSpace::Linear);
        assert!(
            srgb[0] > linear[0] + 20,
            "{} against {}",
            srgb[0],
            linear[0]
        );
    }

    #[test]
    fn transparent_texels_add_no_color() {
        // Left half opaque red, right half clear green.
        let mut pixels = Vec::new();
        for x in 0..8 {
            pixels.extend_from_slice(if x < 4 {
                &[255, 0, 0, 255]
            } else {
                &[0, 255, 0, 0]
            });
        }
        let out = halve_mip(&pixels, 8, 1, MipSpace::Srgb);
        // The first output texel sees only red.
        assert_eq!(&out[..4], [255, 0, 0, 255]);
        // The last sees only clear texels, so the plain color stays.
        assert_eq!(&out[12..16], [0, 255, 0, 0]);
    }

    #[test]
    fn coverage_is_kept() {
        let mut pixels: Vec<u8> = (0..100u32)
            .flat_map(|i| [0, 0, 0, (i * 255 / 99) as u8])
            .collect();
        let target = alpha_coverage(&pixels, 128);
        // A thinner mip: every alpha scaled down.
        for texel in pixels.chunks_exact_mut(4) {
            texel[3] = (f64::from(texel[3]) * 0.7) as u8;
        }
        assert!(alpha_coverage(&pixels, 128) < target);
        scale_alpha_coverage(&mut pixels, 128, target);
        assert!(alpha_coverage(&pixels, 128) >= target);
    }

    #[test]
    fn coverage_scaling_ignores_all_or_nothing() {
        let mut pixels = solid(2, 2, [0, 0, 0, 100]);
        scale_alpha_coverage(&mut pixels, 128, 0.0);
        scale_alpha_coverage(&mut pixels, 128, 1.0);
        assert_eq!(pixels, solid(2, 2, [0, 0, 0, 100]));
    }
}
