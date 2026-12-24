//! HorusGram Hybrid Rust Visual, Animation & Messaging Engine (`horusgram_rs`).
//! Exposes a zero-dependency C ABI loaded dynamically by HorusGram Desktop.

pub mod anim;
pub mod blur;
pub mod bubble3d;
pub mod glass;
pub mod messaging;
pub mod palette;
pub mod webview;

use anim::{HorusGiftPhysicsState, HorusSpringState};
use bubble3d::HorusGiftOrbLayout;

const MAX_IMAGE_DIM: usize = 8192;
const MAX_UTF8_BYTES: usize = 1024 * 1024;

#[inline]
fn checked_rgba_buffer(
    width: i32,
    height: i32,
    stride: i32,
) -> Option<(usize, usize, usize, usize)> {
    if width <= 0 || height <= 0 || stride <= 0 {
        return None;
    }
    let w = width as usize;
    let h = height as usize;
    let s = stride as usize;
    if w > MAX_IMAGE_DIM || h > MAX_IMAGE_DIM {
        return None;
    }
    let row_bytes = w.checked_mul(4)?;
    if s < row_bytes || s > MAX_IMAGE_DIM * 8 {
        return None;
    }
    let len = (h - 1).checked_mul(s)?.checked_add(row_bytes)?;
    Some((w, h, s, len))
}

/// ABI version checked by C++ bridge on startup.
#[no_mangle]
pub extern "C" fn horus_rs_abi_version() -> u32 {
    3
}

/// Fast in-place 3-pass sliding-window Gaussian-equivalent blur on BGRA32 premultiplied buffers.
#[no_mangle]
pub unsafe extern "C" fn horus_blur_bgra_inplace(
    data: *mut u8,
    width: i32,
    height: i32,
    stride: i32,
    radius: i32,
) -> i32 {
    if data.is_null() || radius <= 0 {
        return 0;
    }
    let (w, h, s, len) = match checked_rgba_buffer(width, height, stride) {
        Some(v) => v,
        None => return 0,
    };
    let slice = std::slice::from_raw_parts_mut(data, len);
    if blur::blur_bgra_inplace(slice, w, h, s, (radius as usize).min(64)) {
        1
    } else {
        0
    }
}

/// Fused saturation boost + fast blur for frosted glass media backdrops.
#[no_mangle]
pub unsafe extern "C" fn horus_prepare_glass_backdrop(
    data: *mut u8,
    width: i32,
    height: i32,
    stride: i32,
    saturation: f32,
    blur_radius: i32,
) -> i32 {
    if data.is_null() {
        return 0;
    }
    let (w, h, s, len) = match checked_rgba_buffer(width, height, stride) {
        Some(v) => v,
        None => return 0,
    };
    let slice = std::slice::from_raw_parts_mut(data, len);
    if glass::prepare_glass_backdrop(
        slice,
        w,
        h,
        s,
        saturation,
        (blur_radius.max(0) as usize).min(64),
    ) {
        1
    } else {
        0
    }
}

/// Single-pass analytical SDF renderer for Graphite frosted-glass panels.
#[no_mangle]
pub unsafe extern "C" fn horus_render_glass_panel(
    out: *mut u8,
    width: i32,
    height: i32,
    stride: i32,
    radius_px: f32,
    tint_argb: u32,
    strength: f32,
    border_px: f32,
) -> i32 {
    if out.is_null() {
        return 0;
    }
    let (w, h, s, len) = match checked_rgba_buffer(width, height, stride) {
        Some(v) => v,
        None => return 0,
    };
    let slice = std::slice::from_raw_parts_mut(out, len);
    if glass::render_glass_panel(slice, w, h, s, radius_px, tint_argb, strength, border_px) {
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
    if data.is_null() {
        return 0;
    }
    let (w, h, s, len) = match checked_rgba_buffer(width, height, stride) {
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
    if out.is_null() {
        return 0;
    }
    let (w, h, s, len) = match checked_rgba_buffer(width, height, stride) {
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

/// Evaluates smooth UI easing curves in Rust.
#[no_mangle]
pub extern "C" fn horus_ease(curve_id: i32, t: f64) -> f64 {
    anim::ease_value(curve_id, t)
}

/// Steps a 1D damped spring animation in Rust.
#[no_mangle]
pub extern "C" fn horus_spring_step(
    pos: f64,
    vel: f64,
    target: f64,
    stiffness: f64,
    damping: f64,
    dt: f64,
) -> HorusSpringState {
    anim::spring_step(pos, vel, target, stiffness, damping, dt)
}

/// Steps 2D spring + soft wall-bounce physics for an orbiting 3D gift bubble.
#[no_mangle]
pub extern "C" fn horus_step_gift_physics(
    state: HorusGiftPhysicsState,
    is_held: i32,
    is_hovered: i32,
    dt: f64,
    base_cx: f64,
    base_cy: f64,
    min_x: f64,
    max_x: f64,
    min_y: f64,
    max_y: f64,
) -> HorusGiftPhysicsState {
    anim::step_gift_physics(
        state,
        is_held != 0,
        is_hovered != 0,
        dt,
        base_cx,
        base_cy,
        min_x,
        max_x,
        min_y,
        max_y,
    )
}

/// Returns 1 if an identical message to `peer_id` was just sent within 450 ms, else 0.
#[no_mangle]
pub unsafe extern "C" fn horus_check_duplicate_send(
    peer_id: u64,
    utf8_ptr: *const u8,
    utf8_len: i32,
    now_ms: i64,
) -> i32 {
    if utf8_ptr.is_null() || utf8_len <= 0 || utf8_len as usize > MAX_UTF8_BYTES {
        return 0;
    }
    let slice = std::slice::from_raw_parts(utf8_ptr, utf8_len as usize);
    if messaging::is_duplicate_send(peer_id, slice, now_ms) {
        1
    } else {
        0
    }
}

/// Sanitizes plain outgoing UTF-8 text. Returns `-1` if unchanged (zero-copy fast path),
/// or `>= 0` byte length written to `out_ptr`.
#[no_mangle]
pub unsafe extern "C" fn horus_sanitize_outgoing_utf8(
    in_ptr: *const u8,
    in_len: i32,
    out_ptr: *mut u8,
    out_cap: i32,
) -> i32 {
    if in_ptr.is_null()
        || in_len <= 0
        || in_len as usize > MAX_UTF8_BYTES
        || out_ptr.is_null()
        || out_cap < in_len
    {
        return -1;
    }
    let bytes = std::slice::from_raw_parts(in_ptr, in_len as usize);
    let input = match std::str::from_utf8(bytes) {
        Ok(s) => s,
        Err(_) => return -1,
    };
    let out = std::slice::from_raw_parts_mut(out_ptr, out_cap as usize);
    match messaging::sanitize_outgoing_utf8(input, out) {
        Some(written) => written as i32,
        None => -1,
    }
}

/// Counts exact Telegram UTF-16 code units in UTF-8 text.
#[no_mangle]
pub unsafe extern "C" fn horus_utf16_len(utf8_ptr: *const u8, utf8_len: i32) -> i32 {
    if utf8_ptr.is_null() || utf8_len <= 0 || utf8_len as usize > MAX_UTF8_BYTES {
        return 0;
    }
    let bytes = std::slice::from_raw_parts(utf8_ptr, utf8_len as usize);
    match std::str::from_utf8(bytes) {
        Ok(s) => messaging::utf16_code_units(s) as i32,
        Err(_) => 0,
    }
}

/// Opens a tracked Mini App WebView session in Rust.
#[no_mangle]
pub extern "C" fn horus_webview_session_open(now_ms: i64) -> u64 {
    webview::session_open(now_ms)
}

/// Closes a tracked Mini App WebView session in Rust.
#[no_mangle]
pub extern "C" fn horus_webview_session_close(session_id: u64) {
    webview::session_close(session_id);
}

/// Validates a Mini App URL before navigation or external opening. Returns 1 if allowed, 0 if blocked.
#[no_mangle]
pub unsafe extern "C" fn horus_webview_check_navigation(
    session_id: u64,
    url_ptr: *const u8,
    url_len: i32,
    is_external_link: i32,
) -> i32 {
    if url_ptr.is_null() || url_len <= 0 {
        return 0;
    }
    let bytes = std::slice::from_raw_parts(url_ptr, url_len as usize);
    let url = match std::str::from_utf8(bytes) {
        Ok(s) => s,
        Err(_) => return 0,
    };
    if webview::check_navigation(session_id, url, is_external_link != 0) {
        1
    } else {
        0
    }
}

/// Pre-validates and rate-limits a Mini App JS->Native IPC JSON payload.
/// Returns 0=OK, 1=size invalid, 2=malformed/depth bomb, 3=rate limited.
#[no_mangle]
pub unsafe extern "C" fn horus_webview_validate_ipc(
    session_id: u64,
    payload_ptr: *const u8,
    payload_len: i32,
    now_ms: i64,
) -> i32 {
    if payload_ptr.is_null() || payload_len <= 0 {
        return 1;
    }
    let bytes = std::slice::from_raw_parts(payload_ptr, payload_len as usize);
    webview::validate_ipc(session_id, bytes, now_ms)
}

/// Copies the Rust memory-reclamation JS snippet into `out_ptr`. Returns written byte length.
#[no_mangle]
pub unsafe extern "C" fn horus_webview_memory_cleanup_js(
    out_ptr: *mut u8,
    out_cap: i32,
) -> i32 {
    let js = webview::MEMORY_CLEANUP_JS;
    if out_ptr.is_null() || out_cap < js.len() as i32 {
        return js.len() as i32;
    }
    std::ptr::copy_nonoverlapping(js.as_ptr(), out_ptr, js.len());
    js.len() as i32
}

/// Copies the Rust Graphite Mini App CSS polish JS snippet into `out_ptr`. Returns written byte length.
#[no_mangle]
pub unsafe extern "C" fn horus_webview_graphite_css_js(
    out_ptr: *mut u8,
    out_cap: i32,
) -> i32 {
    let js = webview::GRAPHITE_POLISH_JS;
    if out_ptr.is_null() || out_cap < js.len() as i32 {
        return js.len() as i32;
    }
    std::ptr::copy_nonoverlapping(js.as_ptr(), out_ptr, js.len());
    js.len() as i32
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
        let mid = (h / 2) * stride + (w / 2) * 4;
        assert!(buf[mid] > 70 && buf[mid] < 170, "mid={}", buf[mid]);
        assert!(buf[0] >= 198);
        println!("Blur 480x270 r=10 took {:?}", dt);
    }

    #[test]
    fn test_glass_backdrop_and_panel() {
        let w = 240;
        let h = 140;
        let stride = w * 4;
        let mut bg = vec![120u8; stride * h];
        assert!(glass::prepare_glass_backdrop(&mut bg, w, h, stride, 1.35, 7));

        let mut panel = vec![0u8; stride * h];
        let t0 = Instant::now();
        assert!(glass::render_glass_panel(&mut panel, w, h, stride, 20.0, 0xFF7A5CFF, 1.0, 1.0));
        let dt = t0.elapsed();
        assert_eq!(panel[3], 0, "rounded corner should be transparent");
        let mid = (h / 2) * stride + (w / 2) * 4;
        assert!(panel[mid + 3] > 0, "panel interior should have frosted veil");
        println!("Glass panel 240x140 SDF took {:?}", dt);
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
            p.copy_from_slice(&[230, 70, 175, 255]);
        }
        let argb = palette::extract_cover_tint(&vibrant, w, h, stride);
        assert_eq!(argb >> 24, 0xFF);
        assert_ne!(argb & 0x00FF_FFFF, 0);
    }

    #[test]
    fn test_bubble3d_and_spring_physics() {
        let orb = bubble3d::compute_gift_orb(
            0, 6, 0.5, 0.1, 1.2, 1.0,
            100.0, 20.0, 120.0, 120.0, 360.0,
            0.3, 0.0, 0.0, 0.0,
        );
        assert!(orb.bubble_radius > 15.0);

        let side = 160;
        let stride = side * 4;
        let mut buf = vec![0u8; stride * side];
        assert!(bubble3d::render_gift_bubble(
            &mut buf, side, side, stride,
            52.0, 1.5, 2, 0.85, 0.4,
            0xFF7A5CFF, 0xFFFF6EB4, true,
        ));
        let center = (side / 2) * stride + (side / 2) * 4;
        assert!(buf[center + 3] > 100);

        let st = anim::step_gift_physics(
            HorusGiftPhysicsState {
                drag_x: 80.0,
                drag_y: -30.0,
                vel_x: 200.0,
                vel_y: 0.0,
                hover: 0.0,
                grab: 1.0,
            },
            false,
            true,
            0.016,
            180.0,
            80.0,
            30.0,
            240.0,
            30.0,
            150.0,
        );
        assert!(st.hover > 0.0);
        assert!(st.grab < 1.0);
        // Should bounce at max_x = 240 because 180 + 80 = 260 > 240.
        assert!(st.vel_x < 0.0);
    }

    #[test]
    fn test_messaging_dedup_and_sanitizer() {
        assert!(!messaging::is_duplicate_send(12345, b"hello", 1000));
        assert!(messaging::is_duplicate_send(12345, b"hello", 1200));
        assert!(!messaging::is_duplicate_send(12345, b"hello", 1600));
        assert!(!messaging::is_duplicate_send(99999, b"hello", 1250));

        let mut out = [0u8; 64];
        assert!(messaging::sanitize_outgoing_utf8("Привет мир 🔥", &mut out).is_none());
        let dirty = "Привет\u{202E}мир\r\n";
        let n = messaging::sanitize_outgoing_utf8(dirty, &mut out).unwrap();
        assert_eq!(std::str::from_utf8(&out[..n]).unwrap(), "Приветмир\n");
        assert_eq!(messaging::utf16_code_units("A🔥"), 3);
    }

    #[test]
    fn test_webview_security_ipc_and_lifecycle() {
        let sid = webview::session_open(1000);
        assert!(sid > 0);
        assert!(webview::check_navigation(sid, "https://app.tonkeeper.com/pay", false));
        assert!(webview::check_navigation(sid, "tg://resolve?domain=durov", true));
        assert!(!webview::check_navigation(sid, "javascript:alert(1)", false));
        assert!(!webview::check_navigation(sid, "file:///C:/Windows/win.ini", false));
        assert!(!webview::check_navigation(sid, "https://user:pass@evil.com/", true));
        assert!(!webview::check_navigation(sid, "http://169.254.169.254/latest/meta-data", false));
        assert!(!webview::check_navigation(sid, "ms-msdt:/id", true));
        // Obfuscated SSRF & authority confusion bypass attempts must all be blocked.
        assert!(!webview::check_navigation(sid, "http://2130706433/", true));
        assert!(!webview::check_navigation(sid, "http://0x7f000001/", true));
        assert!(!webview::check_navigation(sid, "http://0177.0.0.1/", true));
        assert!(!webview::check_navigation(sid, "http://[::ffff:127.0.0.1]/", true));
        assert!(!webview::check_navigation(sid, "http://sub.localhost./", true));
        assert!(!webview::check_navigation(sid, "https://127.0.0.1\\@trusted.com", true));
        // Overflow-guarded FFI dimensions must be rejected safely.
        assert!(checked_rgba_buffer(0x4000_0000, 10, 100).is_none());
        assert!(checked_rgba_buffer(10000, 10000, 40000).is_none());

        assert_eq!(webview::validate_ipc(sid, br#"["web_app_ready",{}]"#, 1010), 0);
        // Deep JSON nesting bomb (>32) must be rejected.
        let bomb = format!("{}{}", "[".repeat(40), "]".repeat(40));
        assert_eq!(webview::validate_ipc(sid, bomb.as_bytes(), 1020), 2);
        // Flood protection: >80 rapid messages at the same timestamp must trigger rate limit (3).
        let mut hit_limit = false;
        for _ in 0..100 {
            if webview::validate_ipc(sid, br#"["web_app_ready"]"#, 1030) == 3 {
                hit_limit = true;
                break;
            }
        }
        assert!(hit_limit);
        webview::session_close(sid);
    }
}
