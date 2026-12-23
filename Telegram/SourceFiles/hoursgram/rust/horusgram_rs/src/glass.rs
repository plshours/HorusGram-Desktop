//! HorusGram Graphite & Frosted Glass surface rendering in Rust.
//! - `prepare_glass_backdrop`: fused saturation boost + cache-friendly StackBlur.
//! - `render_glass_panel`: single-pass analytical SDF rounded glass highlight + specular border.

use crate::blur::blur_bgra_inplace;

/// Boosts saturation in-place on a BGRA32 premultiplied image and applies fast 3-pass blur.
pub fn prepare_glass_backdrop(
    data: &mut [u8],
    width: usize,
    height: usize,
    stride: usize,
    saturation: f32,
    blur_radius: usize,
) -> bool {
    if width == 0 || height == 0 || stride < width * 4 {
        return false;
    }
    let required = (height - 1).saturating_mul(stride).saturating_add(width * 4);
    if data.len() < required {
        return false;
    }

    if (saturation - 1.0).abs() > 0.01 {
        let sat = saturation.clamp(0.0, 2.5);
        for y in 0..height {
            let row = &mut data[y * stride..y * stride + width * 4];
            for x in 0..width {
                let o = x * 4;
                let b = row[o] as f32;
                let g = row[o + 1] as f32;
                let r = row[o + 2] as f32;
                let a = row[o + 3] as f32;
                let gray = 0.299 * r + 0.587 * g + 0.114 * b;
                let cap = a.max(0.0);
                row[o] = (gray + (b - gray) * sat).clamp(0.0, cap) as u8;
                row[o + 1] = (gray + (g - gray) * sat).clamp(0.0, cap) as u8;
                row[o + 2] = (gray + (r - gray) * sat).clamp(0.0, cap) as u8;
            }
        }
    }

    if blur_radius > 0 {
        blur_bgra_inplace(data, width, height, stride, blur_radius)
    } else {
        true
    }
}

/// Signed distance to a rounded rectangle centered at `(0, 0)` with half-extents `(hx, hy)`.
#[inline]
fn sd_rounded_box(px: f32, py: f32, hx: f32, hy: f32, r: f32) -> f32 {
    let qx = px.abs() - hx + r;
    let qy = py.abs() - hy + r;
    let outside = (qx.max(0.0) * qx.max(0.0) + qy.max(0.0) * qy.max(0.0)).sqrt();
    let inside = qx.max(qy).min(0.0);
    outside + inside - r
}

/// Renders HorusGram's iOS/Graphite frosted-glass overlay (base glass veil + top sheen +
/// subtle adaptive tint + luminous top-to-bottom 1px specular border) in a single fused SDF pass.
pub fn render_glass_panel(
    out: &mut [u8],
    width: usize,
    height: usize,
    stride: usize,
    radius_px: f32,
    tint_argb: u32,
    strength: f32,
    border_px: f32,
) -> bool {
    if width == 0 || height == 0 || stride < width * 4 {
        return false;
    }
    let required = (height - 1).saturating_mul(stride).saturating_add(width * 4);
    if out.len() < required {
        return false;
    }

    let w_f = width as f32;
    let h_f = height as f32;
    let hx = w_f * 0.5;
    let hy = h_f * 0.5;
    let r = radius_px.clamp(0.0, hx.min(hy));
    let s = strength.clamp(0.0, 3.0);
    let bw = border_px.clamp(0.75, 3.0);

    let tint_a = ((tint_argb >> 24) & 0xFF) as f32 / 255.0;
    let tint_r = ((tint_argb >> 16) & 0xFF) as f32 / 255.0;
    let tint_g = ((tint_argb >> 8) & 0xFF) as f32 / 255.0;
    let tint_b = (tint_argb & 0xFF) as f32 / 255.0;
    let use_tint = tint_a > 0.01;
    let inv_h = 1.0 / h_f.max(1.0);

    let base_veil_a = (16.0 * s / 255.0).min(0.35);
    let sheen_max_a = (18.0 * s / 255.0).min(0.35);
    let rim_top_a = (38.0 * s / 255.0).min(0.55);
    let rim_bot_a = (10.0 * s / 255.0).min(0.25);

    for py in 0..height {
        let fy = (py as f32 + 0.5) * inv_h; // 0 at top, 1 at bottom
        let cy = py as f32 + 0.5 - hy;
        let row = &mut out[py * stride..py * stride + width * 4];

        // Vertical sheen & border alpha depend only on `py`.
        let sheen_a = if fy < 0.45 {
            sheen_max_a * (1.0 - fy / 0.45)
        } else {
            0.0
        };
        let body_white_a = (base_veil_a + sheen_a).min(0.55);
        let rim_a = rim_top_a + (rim_bot_a - rim_top_a) * fy;

        for px in 0..width {
            let cx = px as f32 + 0.5 - hx;
            let d = sd_rounded_box(cx, cy, hx - 0.5, hy - 0.5, r);

            let inside_cov = (0.5 - d).clamp(0.0, 1.0);
            if inside_cov <= 0.001 {
                let o = px * 4;
                row[o] = 0;
                row[o + 1] = 0;
                row[o + 2] = 0;
                row[o + 3] = 0;
                continue;
            }

            // White translucent veil + top sheen.
            let mut pr = body_white_a * inside_cov;
            let mut pg = pr;
            let mut pb = pr;
            let mut pa = pr;

            // Optional soft adaptive tint inside glass.
            if use_tint {
                let ta = (tint_a * 0.14 * s).min(0.22) * inside_cov;
                let inv = 1.0 - ta;
                pr = tint_r * ta + pr * inv;
                pg = tint_g * ta + pg * inv;
                pb = tint_b * ta + pb * inv;
                pa = ta + pa * inv;
            }

            // Crisp luminous glass edge along the inner contour.
            if d > -(bw + 1.0) {
                let edge_cov = (inside_cov - (0.5 - (d + bw)).clamp(0.0, 1.0)).clamp(0.0, 1.0);
                if edge_cov > 0.001 {
                    let ea = rim_a * edge_cov;
                    let inv = 1.0 - ea;
                    pr = ea + pr * inv;
                    pg = ea + pg * inv;
                    pb = ea + pb * inv;
                    pa = ea + pa * inv;
                }
            }

            let o = px * 4;
            row[o] = (pb.clamp(0.0, 1.0) * 255.0 + 0.5) as u8;
            row[o + 1] = (pg.clamp(0.0, 1.0) * 255.0 + 0.5) as u8;
            row[o + 2] = (pr.clamp(0.0, 1.0) * 255.0 + 0.5) as u8;
            row[o + 3] = (pa.clamp(0.0, 1.0) * 255.0 + 0.5) as u8;
        }
    }

    true
}
