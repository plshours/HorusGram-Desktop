//! HorusGram 3D Orbiting Gift Bubbles:
//! 1. Orbital 3D projection & depth layout (`compute_gift_orb`).
//! 2. Single-pass fused SDF rasterizer for organic iridescent liquid-glass soap bubbles
//!    directly into premultiplied BGRA8888 buffers (replacing 7 QPainter gradient/clip passes).

use std::f64::consts::TAU;

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct HorusGiftOrbLayout {
    pub index: i32,
    pub center_x: f64,
    pub center_y: f64,
    pub z: f64,
    pub scale: f64,
    pub bubble_radius: f64,
    pub opacity: f64,
    pub wobble_phase: f64,
}

pub fn compute_gift_orb(
    index: i32,
    count: i32,
    orbit_angle: f64,
    pitch: f64,
    wobble_time: f64,
    progress: f64,
    userpic_x: f64,
    userpic_y: f64,
    userpic_w: f64,
    userpic_h: f64,
    top_bar_width: f64,
    hover_amount: f64,
    drag_dx: f64,
    drag_dy: f64,
    grab_strength: f64,
) -> HorusGiftOrbLayout {
    let clamped_progress = progress.clamp(0.0, 1.0);
    let hover = hover_amount.clamp(0.0, 1.0);
    let grab = grab_strength.clamp(0.0, 1.0);
    let clamped_pitch = pitch.clamp(-0.75, 0.75);

    let aw = userpic_w.max(1.0);
    let ah = userpic_h.max(1.0);
    let acx = userpic_x + aw * 0.5;
    let acy = userpic_y + ah * 0.46;

    let safe_count = count.max(1) as f64;
    let idx = index as f64;
    let base_angle = (TAU * idx) / safe_count;
    let angle = base_angle + orbit_angle;

    let max_rx = (aw * 0.88).max(top_bar_width * 0.42 - aw * 0.24);
    let rx = (aw * 1.22).min(max_rx);
    let ry = ah * 0.33;

    let inclination = 0.21 * (idx * 2.13 + 0.55).sin();
    let bob = ah * 0.044 * (wobble_time * 1.35 + idx * 1.65).sin();

    let x_offset = rx * angle.cos();
    let raw_z = angle.sin();
    let raw_y = ry * (angle + 0.30).sin()
        + inclination * ah * (angle * 0.5 + idx * 0.9).cos()
        + bob;

    let cos_p = clamped_pitch.cos();
    let sin_p = clamped_pitch.sin();
    let y_offset = raw_y * cos_p + (raw_z * ah * 0.36) * sin_p;
    let orbit_z = (raw_z * cos_p - (raw_y / (ah * 0.45).max(1.0)) * sin_p).clamp(-1.0, 1.0);
    let z = orbit_z * (1.0 - grab) + grab;

    let depth = (z + 1.0) * 0.5;
    let persp_scale = 0.64 + 0.48 * depth;
    let hover_boost = 1.0 + 0.11 * hover + 0.10 * grab;
    let scale = persp_scale * hover_boost;

    let collapse_ease = 1.0 - (1.0 - clamped_progress) * (1.0 - clamped_progress);
    let base_radius = (aw * 0.232).max(19.0);
    let bubble_radius = base_radius * scale * (0.40 + 0.60 * clamped_progress);

    let userpic_bottom = userpic_y + ah;
    let max_center_y = userpic_bottom - bubble_radius * 0.12;
    let min_center_y = (bubble_radius + 4.0).max(userpic_y - ah * 0.20);
    let base_y = (acy + y_offset * clamped_progress).clamp(min_center_y, min_center_y.max(max_center_y));

    HorusGiftOrbLayout {
        index,
        center_x: acx + x_offset * collapse_ease + drag_dx * clamped_progress,
        center_y: base_y + drag_dy * clamped_progress,
        z,
        scale,
        bubble_radius,
        opacity: (0.66 + 0.34 * depth) * clamped_progress,
        wobble_phase: wobble_time * 1.45 + idx * 1.2,
    }
}

#[inline]
fn unpack_rgb(argb: u32) -> (f32, f32, f32) {
    (
        ((argb >> 16) & 0xFF) as f32 / 255.0,
        ((argb >> 8) & 0xFF) as f32 / 255.0,
        (argb & 0xFF) as f32 / 255.0,
    )
}

#[inline]
fn mix3(a: (f32, f32, f32), b: (f32, f32, f32), t: f32) -> (f32, f32, f32) {
    let w = t.clamp(0.0, 1.0);
    (
        a.0 + (b.0 - a.0) * w,
        a.1 + (b.1 - a.1) * w,
        a.2 + (b.2 - a.2) * w,
    )
}

#[inline]
fn mix_white(c: (f32, f32, f32), w: f32) -> (f32, f32, f32) {
    mix3(c, (1.0, 1.0, 1.0), w)
}

#[inline]
fn shift_hue_soft(c: (f32, f32, f32), deg: f32, lighten: f32) -> (f32, f32, f32) {
    let max = c.0.max(c.1).max(c.2);
    let min = c.0.min(c.1).min(c.2);
    let l = (max + min) * 0.5;
    let d = max - min;
    if d < 1e-4 {
        return mix_white(c, lighten);
    }
    let s = if l > 0.5 { d / (2.0 - max - min).max(1e-5) } else { d / (max + min).max(1e-5) };
    let mut h = if (max - c.0).abs() < 1e-5 {
        (c.1 - c.2) / d + if c.1 < c.2 { 6.0 } else { 0.0 }
    } else if (max - c.1).abs() < 1e-5 {
        (c.2 - c.0) / d + 2.0
    } else {
        (c.0 - c.1) / d + 4.0
    };
    h = (h / 6.0 + deg / 360.0).rem_euclid(1.0);
    let ns = (s * 1.08).clamp(0.12, 1.0);
    let nl = (l + (1.0 - l) * lighten.clamp(0.0, 1.0)).clamp(0.16, 0.96);
    let (r, g, b) = crate::palette::hsl_to_rgb(h, ns, nl);
    (r as f32 / 255.0, g as f32 / 255.0, b as f32 / 255.0)
}

#[inline]
fn blend_over(dst: &mut [f32; 4], src_rgb: (f32, f32, f32), src_a: f32) {
    let a = src_a.clamp(0.0, 1.0);
    if a <= 1e-4 {
        return;
    }
    let inv = 1.0 - a;
    dst[0] = src_rgb.0 * a + dst[0] * inv;
    dst[1] = src_rgb.1 * a + dst[1] * inv;
    dst[2] = src_rgb.2 * a + dst[2] * inv;
    dst[3] = a + dst[3] * inv;
}

/// Renders the organic iridescent liquid-glass soap bubble (background shadow + glass body +
/// iridescent inner rim + specular highlight + bounce glow + stardust glints + outer rim)
/// into a premultiplied BGRA8888 buffer in a single fused pixel loop.
///
/// The bubble is centered at `(width/2, height/2)` with radius `radius_px` (in buffer pixels).
#[allow(clippy::too_many_arguments)]
pub fn render_gift_bubble(
    out: &mut [u8],
    width: usize,
    height: usize,
    stride: usize,
    radius_px: f32,
    wobble_phase: f32,
    seed: i32,
    depth: f32,
    hover: f32,
    core_argb: u32,
    edge_argb: u32,
    has_gift_bg: bool,
) -> bool {
    if width == 0 || height == 0 || radius_px < 2.0 || stride < width * 4 {
        return false;
    }
    let required = (height - 1).saturating_mul(stride).saturating_add(width * 4);
    if out.len() < required {
        return false;
    }

    let depth = depth.clamp(0.0, 1.0);
    let hover = hover.clamp(0.0, 1.0);
    let r = radius_px;
    let inv_r = 1.0 / r;
    let cx = width as f32 * 0.5;
    let cy = height as f32 * 0.5;

    let core = unpack_rgb(core_argb);
    let edge = unpack_rgb(edge_argb);

    let s1 = seed as f32 * 1.37 + 0.45;
    let s2 = seed as f32 * 2.11 + 1.25;

    // Precompute palette stops once per bubble (outside the pixel loop!).
    let body0 = mix_white(core, 0.16);
    let body1 = mix3(core, edge, 0.55);
    let body2 = mix_white(edge, 0.22);
    let body3 = mix_white(core, 0.52);

    let irid_stops = if has_gift_bg {
        [
            mix_white(core, 0.52),
            shift_hue_soft(core, 24.0, 0.34),
            mix_white(edge, 0.28),
            shift_hue_soft(core, -26.0, 0.38),
        ]
    } else {
        [
            (1.0, 214.0 / 255.0, 130.0 / 255.0),
            (1.0, 136.0 / 255.0, 192.0 / 255.0),
            (146.0 / 255.0, 124.0 / 255.0, 1.0),
            (126.0 / 255.0, 206.0 / 255.0, 1.0),
        ]
    };

    let outer_stops = [
        mix_white(core, 0.68),
        shift_hue_soft(core, 22.0, 0.52),
        mix_white(edge, 0.45),
        shift_hue_soft(core, -22.0, 0.56),
    ];

    let spec_mid = mix_white(core, 0.75);
    let bounce0 = mix_white(core, 0.55);
    let bounce1 = mix_white(edge, 0.35);
    let star_col = mix_white(core, 0.85);

    let shadow_alpha = (24.0 + 42.0 * depth + 16.0 * hover) / 255.0;
    let film_alpha = (145.0 + 45.0 * depth + 35.0 * hover) / 255.0;
    let rim_alpha = (175.0 + 55.0 * depth + 25.0 * hover) / 255.0;

    let irid_rot = (wobble_phase * 0.349 + seed as f32 * 0.995).rem_euclid(std::f32::consts::TAU);
    let outer_rot = (irid_rot + 0.698).rem_euclid(std::f32::consts::TAU);

    let inner_rim_w = (r * 0.16).max(2.2);
    let outer_rim_half_w = (r * 0.036).max(0.95);

    // Precompute 3 stardust glints in normalized coordinates.
    let mut stars = [(0.0f32, 0.0f32, 0.0f32, 0.0f32); 3];
    for (s, slot) in stars.iter_mut().enumerate() {
        let sf = s as f32;
        let sa = wobble_phase * 0.35 + seed as f32 * 1.9 + sf * 2.09;
        let sr = r * (0.50 + 0.22 * if s % 2 == 0 { 1.0 } else { 0.65 });
        let twinkle = 0.45 + 0.55 * (wobble_phase * 2.1 + sf * 2.3).sin();
        let dot_r = (r * 0.036 * (0.8 + 0.4 * twinkle)).max(1.0);
        *slot = (sr * sa.cos(), sr * sa.sin(), dot_r, (155.0 / 255.0) * twinkle);
    }

    let sample_conical = |stops: &[(f32, f32, f32); 4], ang: f32, rot: f32| -> (f32, f32, f32) {
        let t = ((ang - rot).rem_euclid(std::f32::consts::TAU)) / std::f32::consts::TAU;
        let scaled = t * 4.0;
        let i0 = (scaled.floor() as usize) & 3;
        let i1 = (i0 + 1) & 3;
        mix3(stops[i0], stops[i1], scaled.fract())
    };

    for py in 0..height {
        let dy = py as f32 + 0.5 - cy;
        let row = &mut out[py * stride..py * stride + width * 4];

        for px in 0..width {
            let dx = px as f32 + 0.5 - cx;
            let dist_sq = dx * dx + dy * dy;

            // Fast outer bounding reject.
            let max_bound = r * 1.34;
            if dist_sq > max_bound * max_bound {
                let o = px * 4;
                row[o] = 0;
                row[o + 1] = 0;
                row[o + 2] = 0;
                row[o + 3] = 0;
                continue;
            }

            let mut acc = [0.0f32; 4]; // premultiplied R, G, B, A

            // 1. Soft ambient drop shadow beneath bubble.
            let sdx = dx;
            let sdy = (dy - r * 0.12) / 0.94;
            let sd = (sdx * sdx + sdy * sdy).sqrt() / (r * 1.18);
            if sd < 1.0 {
                let sa = if sd < 0.68 {
                    shadow_alpha * (1.0 - (sd / 0.68) * 0.5)
                } else {
                    shadow_alpha * 0.5 * (1.0 - (sd - 0.68) / 0.32)
                };
                blend_over(&mut acc, (0.03, 0.025, 0.065), sa);
            }

            // 2. Organic deformed bubble SDF.
            let dist = dist_sq.sqrt();
            let theta = dy.atan2(dx);
            let deform = 1.0
                + 0.052 * (2.0 * theta + wobble_phase * 1.12 + s1).sin()
                + 0.032 * (3.0 * theta - wobble_phase * 0.84 + s2).cos();
            let local_r = r * deform;
            let signed_d = dist - local_r; // < 0 inside

            // Smooth analytical anti-aliased interior mask.
            let inside_cov = (0.75 - signed_d).clamp(0.0, 1.0);
            if inside_cov > 0.001 {
                // 2a. Translucent backdrop-tinted glass body radial gradient.
                let bdx = dx + r * 0.14;
                let bdy = dy + r * 0.16;
                let bt = ((bdx * bdx + bdy * bdy).sqrt() / (r * 1.14)).clamp(0.0, 1.0);
                let (bcol, ba) = if bt < 0.60 {
                    let f = bt / 0.60;
                    (mix3(body0, body1, f), (132.0 + 30.0 * f) / 255.0)
                } else if bt < 0.88 {
                    let f = (bt - 0.60) / 0.28;
                    (mix3(body1, body2, f), (162.0 + 32.0 * f) / 255.0)
                } else {
                    let f = (bt - 0.88) / 0.12;
                    (mix3(body2, body3, f), (194.0 + 26.0 * f) / 255.0)
                };
                blend_over(&mut acc, bcol, ba * inside_cov);

                // 2b. Iridescent conical inner rim sweep.
                let rim_dist = -signed_d; // distance inward from edge
                if rim_dist < inner_rim_w {
                    let rim_fade = (1.0 - rim_dist / inner_rim_w).clamp(0.0, 1.0);
                    let rim_strength = rim_fade * rim_fade * film_alpha * inside_cov;
                    let icol = sample_conical(&irid_stops, theta, irid_rot);
                    blend_over(&mut acc, icol, rim_strength);
                }

                // 2c. Crisp top-left liquid glass specular highlight.
                let spx = (dx + r * 0.28) / (r * 0.54);
                let spy = (dy + r * 0.34) / (r * 0.40);
                let sp_d2 = spx * spx + spy * spy;
                if sp_d2 < 1.0 {
                    let sp_d = sp_d2.sqrt();
                    let (scol, sa) = if sp_d < 0.45 {
                        let f = sp_d / 0.45;
                        (mix3((1.0, 0.992, 0.972), spec_mid, f), (170.0 - 102.0 * f) / 255.0)
                    } else {
                        let f = (sp_d - 0.45) / 0.55;
                        (spec_mid, (68.0 * (1.0 - f)) / 255.0)
                    };
                    blend_over(&mut acc, scol, sa * inside_cov);
                }

                // 2d. Subtle bottom-right internal bounce glow.
                let bnx = (dx - r * 0.28) / (r * 0.50);
                let bny = (dy - r * 0.34) / (r * 0.40);
                let bn_d2 = bnx * bnx + bny * bny;
                if bn_d2 < 1.0 {
                    let bn_d = bn_d2.sqrt();
                    let (gcol, ga) = if bn_d < 0.55 {
                        let f = bn_d / 0.55;
                        (mix3(bounce0, bounce1, f), (110.0 - 68.0 * f) / 255.0)
                    } else {
                        let f = (bn_d - 0.55) / 0.45;
                        (bounce1, (42.0 * (1.0 - f)) / 255.0)
                    };
                    blend_over(&mut acc, gcol, ga * inside_cov);
                }

                // 2e. Twinkling stardust glints.
                for &(sx, sy, sr, sa) in &stars {
                    let tx = dx - sx;
                    let ty = dy - sy;
                    let td2 = tx * tx + ty * ty;
                    let lim = sr + 0.85;
                    if td2 < lim * lim {
                        let cov = (sr + 0.5 - td2.sqrt()).clamp(0.0, 1.0);
                        blend_over(&mut acc, star_col, sa * cov * inside_cov);
                    }
                }
            }

            // 3. Crisp outer pearlescent glass outline straddling the SDF contour.
            let edge_abs = signed_d.abs();
            if edge_abs < outer_rim_half_w + 1.0 {
                let ring_cov = (outer_rim_half_w + 0.5 - edge_abs).clamp(0.0, 1.0);
                if ring_cov > 0.001 {
                    let ocol = sample_conical(&outer_stops, theta, outer_rot);
                    blend_over(&mut acc, ocol, rim_alpha * ring_cov);
                }
            }

            // Write premultiplied BGRA8888 pixel.
            let _ = inv_r;
            let o = px * 4;
            row[o] = (acc[2].clamp(0.0, 1.0) * 255.0 + 0.5) as u8;
            row[o + 1] = (acc[1].clamp(0.0, 1.0) * 255.0 + 0.5) as u8;
            row[o + 2] = (acc[0].clamp(0.0, 1.0) * 255.0 + 0.5) as u8;
            row[o + 3] = (acc[3].clamp(0.0, 1.0) * 255.0 + 0.5) as u8;
        }
    }

    true
}
