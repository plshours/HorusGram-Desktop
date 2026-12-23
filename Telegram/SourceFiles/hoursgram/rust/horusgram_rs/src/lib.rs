//! HorusGram Hybrid Rust Visual & Performance Engine (`horusgram_rs`).
//! Exposes a zero-dependency C ABI loaded dynamically by HorusGram Desktop.

pub mod blur;
pub mod bubble3d;
pub mod palette;

use bubble3d::HorusGiftOrbLayout;

/// ABI version checked by C++ bridge on startup.
#[no_mangle]
pub extern "C" fn horus_rs_abi_version() -> u32 {
    1
}

/// Fast in-place 3-pass sliding-window Gaussian-equivalent blur on BGRA32 premultiplied buffers.
/// Returns 1 on success, 0 on invalid inputs.
#[no_mangle]
pub unsafe extern "C" fn horus_blur_bgra_inplace(
    data: *mut u8,
    width: i32,
    height: i32,
    stride: i32,
    radius: i32,
) -> i32 {
    if data.is_null() || width <= 0 || height <= 0 || stride < width * 4 || radius <= 0 {
        return 0;
    }
    let w = width as usize;
    let h = height as usize;
    let s = stride as usize;
    let len = match (h - 1).checked_mul(s).and_then(|v| v.checked_add(w * 4)) {
        Some(v) => v,
        None => return 0,
    };
    let slice = std::slice::from_raw_parts_mut(data, len);
    if blur::blur_bgra_inplace(slice, w, h, s, radius as usize) {
        1
    } else {
        0
    }
}

/// Extracts dominant cover accent tint (`0xAARRGGBB`, or `0` if monochrome/invalid).
#[no_mangle]
pub unsafe extern "C" fn horus_extract_cover_tint(
    data: *const u8,
    width: i32,
    height: i32,
    stride: i32,
) -> u32 {
    if data.is_null() || width <= 0 || height <= 0 || stride < width * 4 {
        return 0;
    }
    let w = width as usize;
    let h = height as usize;
    let s = stride as usize;
    let len = match (h - 1).checked_mul(s).and_then(|v| v.checked_add(w * 4)) {
        Some(v) => v,
        None => return 0,
    };
    let slice = std::slice::from_raw_parts(data, len);
    palette::extract_cover_tint(slice, w, h, s)
}

/// Computes 3D orbital gift bubble layout & depth projection.
#[no_mangle]
pub extern "C" fn horus_compute_gift_orb(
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
    bubble3d::compute_gift_orb(
        index,
        count,
        orbit_angle,
        pitch,
        wobble_time,
        progress,
        userpic_x,
        userpic_y,
        userpic_w,
        userpic_h,
        top_bar_width,
        hover_amount,
        drag_dx,
        drag_dy,
        grab_strength,
    )
}

/// Renders an organic iridescent liquid-glass gift bubble in a single fused pixel pass.
/// Returns 1 on success, 0 on invalid arguments.
#[no_mangle]
pub unsafe extern "C" fn horus_render_gift_bubble(
    out: *mut u8,
    width: i32,
    height: i32,
    stride: i32,
    radius_px: f32,
    wobble_phase: f32,
    seed: i32,
    depth: f32,
    hover: f32,
    core_argb: u32,
    edge_argb: u32,
    has_gift_bg: i32,
) -> i32 {
    if out.is_null() || width <= 0 || height <= 0 || stride < width * 4 {
        return 0;
    }
    let w = width as usize;
    let h = height as usize;
    let s = stride as usize;
    let len = match (h - 1).checked_mul(s).and_then(|v| v.checked_add(w * 4)) {
        Some(v) => v,
        None => return 0,
    };
    let slice = std::slice::from_raw_parts_mut(out, len);
    if bubble3d::render_gift_bubble(
        slice,
        w,
        h,
        s,
        radius_px,
        wobble_phase,
        seed,
        depth,
        hover,
        core_argb,
        edge_argb,
        has_gift_bg != 0,
    ) {
        1
    } else {
        0
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::Instant;

    #[test]
    fn test_blur_preserves_solid_and_smooths_edge() {
        let w = 480;
        let h = 270;
        let stride = w * 4;
        let mut buf = vec![0u8; stride * h];
        for y in 0..h {
            for x in 0..w {
                let o = y * stride + x * 4;
                let v = if x < w / 2 { 200u8 } else { 40u8 };
                buf[o] = v;
                buf[o + 1] = v;
                buf[o + 2] = v;
                buf[o + 3] = 255;
            }
        }
        let t0 = Instant::now();
        assert!(blur::blur_bgra_inplace(&mut buf, w, h, stride, 10));
        let dt = t0.elapsed();
        // Midline should be smoothed between 40 and 200.
        let mid = (h / 2) * stride + (w / 2) * 4;
        assert!(buf[mid] > 70 && buf[mid] < 170, "mid={}", buf[mid]);
        // Far left should remain close to 200.
        assert!(buf[0] >= 195);
        println!("Blur 480x270 r=10 took {:?}", dt);
    }

    #[test]
    fn test_palette_extracts_vibrant_color_and_skips_gray() {
        let w = 128;
        let h = 128;
        let stride = w * 4;
        let mut gray = vec![0u8; stride * h];
        for p in gray.chunks_exact_mut(4) {
            p.copy_from_slice(&[90, 90, 90, 255]);
        }
        assert_eq!(palette::extract_cover_tint(&gray, w, h, stride), 0);

        let mut vibrant = vec![0u8; stride * h];
        for p in vibrant.chunks_exact_mut(4) {
            // BGRA -> vibrant purple/violet
            p.copy_from_slice(&[230, 70, 175, 255]);
        }
        let argb = palette::extract_cover_tint(&vibrant, w, h, stride);
        assert_eq!(argb >> 24, 0xFF);
        assert_ne!(argb & 0x00FF_FFFF, 0);
    }

    #[test]
    fn test_bubble3d_render_and_orbit() {
        let orb = bubble3d::compute_gift_orb(
            0, 6, 0.5, 0.1, 1.2, 1.0,
            100.0, 20.0, 120.0, 120.0, 360.0,
            0.3, 0.0, 0.0, 0.0,
        );
        assert!(orb.bubble_radius > 15.0);
        assert!(orb.opacity > 0.5 && orb.opacity <= 1.0);

        let side = 160;
        let stride = side * 4;
        let mut buf = vec![0u8; stride * side];
        let t0 = Instant::now();
        assert!(bubble3d::render_gift_bubble(
            &mut buf, side, side, stride,
            52.0, 1.5, 2, 0.85, 0.4,
            0xFF7A5CFF, 0xFFFF6EB4, true,
        ));
        let dt = t0.elapsed();
        let center = (side / 2) * stride + (side / 2) * 4;
        assert!(buf[center + 3] > 100, "center alpha should be visible");
        assert_eq!(buf[3], 0, "corner pixel should be transparent");
        println!("Bubble3D 160x160 fused SDF render took {:?}", dt);
    }
}
