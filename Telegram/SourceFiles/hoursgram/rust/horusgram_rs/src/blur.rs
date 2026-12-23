//! Fast zero-allocation-per-frame 3-pass sliding-window box blur (Gaussian approximation)
//! operating directly on Qt `QImage::Format_ARGB32_Premultiplied` (little-endian BGRA8888).

use std::cell::RefCell;

thread_local! {
    static SCRATCH: RefCell<Vec<u8>> = const { RefCell::new(Vec::new()) };
    static COL_SUMS: RefCell<Vec<[u32; 4]>> = const { RefCell::new(Vec::new()) };
}

/// Computes 3 integer box-blur radii whose repeated convolution matches a Gaussian of `sigma`.
#[inline]
fn boxes_for_gauss(radius: usize) -> [usize; 3] {
    let r = radius.clamp(1, 64);
    let r1 = (r * 6 / 10).max(1);
    let r2 = (r * 6 / 10).max(1);
    let r3 = (r.saturating_sub(r1 / 2)).max(1).min(r);
    [r1, r2, r3]
}

#[inline]
fn h_pass(src: &[u8], dst: &mut [u8], w: usize, h: usize, src_stride: usize, dst_stride: usize, r: usize) {
    let diam = (r * 2 + 1) as u32;
    let inv = ((1u64 << 24) + (diam as u64 / 2)) / diam as u64;
    let w_last = w - 1;

    for y in 0..h {
        let srow = &src[y * src_stride..y * src_stride + w * 4];
        let drow = &mut dst[y * dst_stride..y * dst_stride + w * 4];

        let first_b = srow[0] as u32;
        let first_g = srow[1] as u32;
        let first_r = srow[2] as u32;
        let first_a = srow[3] as u32;

        let mut sb = first_b * (r as u32 + 1);
        let mut sg = first_g * (r as u32 + 1);
        let mut sr = first_r * (r as u32 + 1);
        let mut sa = first_a * (r as u32 + 1);

        for i in 1..=r {
            let idx = i.min(w_last) * 4;
            sb += srow[idx] as u32;
            sg += srow[idx + 1] as u32;
            sr += srow[idx + 2] as u32;
            sa += srow[idx + 3] as u32;
        }

        for x in 0..w {
            let out = x * 4;
            drow[out] = (((sb as u64 * inv) + (1u64 << 23)) >> 24).min(255) as u8;
            drow[out + 1] = (((sg as u64 * inv) + (1u64 << 23)) >> 24).min(255) as u8;
            drow[out + 2] = (((sr as u64 * inv) + (1u64 << 23)) >> 24).min(255) as u8;
            drow[out + 3] = (((sa as u64 * inv) + (1u64 << 23)) >> 24).min(255) as u8;

            let add_x = (x + r + 1).min(w_last) * 4;
            let sub_x = x.saturating_sub(r) * 4;

            sb = sb + srow[add_x] as u32 - srow[sub_x] as u32;
            sg = sg + srow[add_x + 1] as u32 - srow[sub_x + 1] as u32;
            sr = sr + srow[add_x + 2] as u32 - srow[sub_x + 2] as u32;
            sa = sa + srow[add_x + 3] as u32 - srow[sub_x + 3] as u32;
        }
    }
}

/// Cache-friendly row-major vertical box pass: maintains `w` running column sums
/// sequentially in L1 cache so every read/write streams linearly across scanlines.
#[inline]
fn v_pass(
    src: &[u8],
    dst: &mut [u8],
    col_sums: &mut [[u32; 4]],
    w: usize,
    h: usize,
    src_stride: usize,
    dst_stride: usize,
    r: usize,
) {
    let diam = (r * 2 + 1) as u32;
    let inv = ((1u64 << 24) + (diam as u64 / 2)) / diam as u64;
    let h_last = h - 1;
    let r1 = (r + 1) as u32;

    // Seed column sums with (r + 1) copies of row 0.
    let row0 = &src[..w * 4];
    for x in 0..w {
        let o = x * 4;
        col_sums[x] = [
            row0[o] as u32 * r1,
            row0[o + 1] as u32 * r1,
            row0[o + 2] as u32 * r1,
            row0[o + 3] as u32 * r1,
        ];
    }
    for i in 1..=r {
        let srow = &src[i.min(h_last) * src_stride..i.min(h_last) * src_stride + w * 4];
        for x in 0..w {
            let o = x * 4;
            let acc = &mut col_sums[x];
            acc[0] += srow[o] as u32;
            acc[1] += srow[o + 1] as u32;
            acc[2] += srow[o + 2] as u32;
            acc[3] += srow[o + 3] as u32;
        }
    }

    for y in 0..h {
        let drow = &mut dst[y * dst_stride..y * dst_stride + w * 4];
        let add_y = (y + r + 1).min(h_last);
        let sub_y = y.saturating_sub(r);
        let add_row = &src[add_y * src_stride..add_y * src_stride + w * 4];
        let sub_row = &src[sub_y * src_stride..sub_y * src_stride + w * 4];

        for x in 0..w {
            let o = x * 4;
            let acc = &mut col_sums[x];
            drow[o] = (((acc[0] as u64 * inv) + (1u64 << 23)) >> 24).min(255) as u8;
            drow[o + 1] = (((acc[1] as u64 * inv) + (1u64 << 23)) >> 24).min(255) as u8;
            drow[o + 2] = (((acc[2] as u64 * inv) + (1u64 << 23)) >> 24).min(255) as u8;
            drow[o + 3] = (((acc[3] as u64 * inv) + (1u64 << 23)) >> 24).min(255) as u8;

            acc[0] = acc[0] + add_row[o] as u32 - sub_row[o] as u32;
            acc[1] = acc[1] + add_row[o + 1] as u32 - sub_row[o + 1] as u32;
            acc[2] = acc[2] + add_row[o + 2] as u32 - sub_row[o + 2] as u32;
            acc[3] = acc[3] + add_row[o + 3] as u32 - sub_row[o + 3] as u32;
        }
    }
}

/// Blurs a BGRA32 premultiplied image in-place using 3 separable box passes.
pub fn blur_bgra_inplace(data: &mut [u8], width: usize, height: usize, stride: usize, radius: usize) -> bool {
    if width == 0 || height == 0 || radius == 0 || stride < width * 4 {
        return false;
    }
    let required = (height - 1).saturating_mul(stride).saturating_add(width * 4);
    if data.len() < required {
        return false;
    }
    let tight_stride = width * 4;
    let tight_len = tight_stride.saturating_mul(height);

    SCRATCH.with(|cell| {
        COL_SUMS.with(|cols_cell| {
            let mut scratch = cell.borrow_mut();
            if scratch.len() < tight_len {
                scratch.resize(tight_len, 0);
            }
            let mut cols = cols_cell.borrow_mut();
            if cols.len() < width {
                cols.resize(width, [0; 4]);
            }
            let tmp = &mut scratch[..tight_len];
            let col_slice = &mut cols[..width];
            let boxes = boxes_for_gauss(radius);

            for &r in &boxes {
                h_pass(data, tmp, width, height, stride, tight_stride, r);
                v_pass(tmp, data, col_slice, width, height, tight_stride, stride, r);
            }
        });
    });
    true
}
