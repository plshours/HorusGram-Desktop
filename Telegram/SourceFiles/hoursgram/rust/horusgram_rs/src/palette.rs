//! Fast strided dominant-accent color extraction for track covers and glass panels.

#[inline]
fn rgb_to_hsl(r: f32, g: f32, b: f32) -> (f32, f32, f32) {
    let max = r.max(g).max(b);
    let min = r.min(g).min(b);
    let l = (max + min) * 0.5;
    let d = max - min;
    if d < 1e-5 {
        return (0.0, 0.0, l);
    }
    let s = if l > 0.5 {
        d / (2.0 - max - min).max(1e-5)
    } else {
        d / (max + min).max(1e-5)
    };
    let mut h = if (max - r).abs() < 1e-5 {
        (g - b) / d + if g < b { 6.0 } else { 0.0 }
    } else if (max - g).abs() < 1e-5 {
        (b - r) / d + 2.0
    } else {
        (r - g) / d + 4.0
    };
    h /= 6.0;
    (h.clamp(0.0, 1.0), s.clamp(0.0, 1.0), l.clamp(0.0, 1.0))
}

#[inline]
fn hue_to_rgb(p: f32, q: f32, mut t: f32) -> f32 {
    if t < 0.0 {
        t += 1.0;
    }
    if t > 1.0 {
        t -= 1.0;
    }
    if t < 1.0 / 6.0 {
        return p + (q - p) * 6.0 * t;
    }
    if t < 0.5 {
        return q;
    }
    if t < 2.0 / 3.0 {
        return p + (q - p) * (2.0 / 3.0 - t) * 6.0;
    }
    p
}

#[inline]
pub fn hsl_to_rgb(h: f32, s: f32, l: f32) -> (u8, u8, u8) {
    if s < 1e-5 {
        let v = (l * 255.0).round().clamp(0.0, 255.0) as u8;
        return (v, v, v);
    }
    let q = if l < 0.5 { l * (1.0 + s) } else { l + s - l * s };
    let p = 2.0 * l - q;
    let r = (hue_to_rgb(p, q, h + 1.0 / 3.0) * 255.0).round().clamp(0.0, 255.0) as u8;
    let g = (hue_to_rgb(p, q, h) * 255.0).round().clamp(0.0, 255.0) as u8;
    let b = (hue_to_rgb(p, q, h - 1.0 / 3.0) * 255.0).round().clamp(0.0, 255.0) as u8;
    (r, g, b)
}

/// Extracts an adaptive HorusGram glass tint (`0xAARRGGBB`) from a BGRA32 cover image.
/// Returns `0` if the image is invalid or nearly monochrome.
pub fn extract_cover_tint(data: &[u8], width: usize, height: usize, stride: usize) -> u32 {
    if width == 0 || height == 0 || stride < width * 4 {
        return 0;
    }
    let required = (height - 1).saturating_mul(stride).saturating_add(width * 4);
    if data.len() < required {
        return 0;
    }

    let step_x = (width / 40).max(1);
    let step_y = (height / 40).max(1);

    let mut sum_r = 0.0f64;
    let mut sum_g = 0.0f64;
    let mut sum_b = 0.0f64;
    let mut sum_w = 0.0f64;

    let mut y = 0;
    while y < height {
        let row = &data[y * stride..y * stride + width * 4];
        let mut x = 0;
        while x < width {
            let o = x * 4;
            let a = row[o + 3] as f32;
            if a >= 32.0 {
                let inv_a = 255.0 / a;
                let b = (row[o] as f32 * inv_a).min(255.0) / 255.0;
                let g = (row[o + 1] as f32 * inv_a).min(255.0) / 255.0;
                let r = (row[o + 2] as f32 * inv_a).min(255.0) / 255.0;

                let max = r.max(g).max(b);
                let min = r.min(g).min(b);
                let chroma = max - min;
                let lum = 0.299 * r + 0.587 * g + 0.114 * b;

                // Favor vibrant mid-tone pixels over near-black or near-white areas.
                let mid_weight = 1.0 - ((lum - 0.48).abs() * 1.45).min(0.85);
                let weight = (0.08 + chroma * chroma * 4.5) * mid_weight;

                sum_r += r as f64 * weight as f64;
                sum_g += g as f64 * weight as f64;
                sum_b += b as f64 * weight as f64;
                sum_w += weight as f64;
            }
            x += step_x;
        }
        y += step_y;
    }

    if sum_w <= 1e-6 {
        return 0;
    }

    let avg_r = (sum_r / sum_w) as f32;
    let avg_g = (sum_g / sum_w) as f32;
    let avg_b = (sum_b / sum_w) as f32;
    let chroma = avg_r.max(avg_g).max(avg_b) - avg_r.min(avg_g).min(avg_b);

    const GRAY_CHROMA: f32 = 0.05;
    const COLOR_CHROMA: f32 = 0.22;
    if chroma <= GRAY_CHROMA {
        return 0;
    }

    let colorful = ((chroma - GRAY_CHROMA) / (COLOR_CHROMA - GRAY_CHROMA)).clamp(0.0, 1.0);
    let (h, s, _) = rgb_to_hsl(avg_r, avg_g, avg_b);
    let final_s = (s * 1.2).clamp(0.28, 0.62) * colorful;
    let (r, g, b) = hsl_to_rgb(h, final_s, 0.42);
    (0xFFu32 << 24) | ((r as u32) << 16) | ((g as u32) << 8) | (b as u32)
}
