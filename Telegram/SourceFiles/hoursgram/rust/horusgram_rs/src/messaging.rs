//! HorusGram Outgoing Message Pipeline & Fast Text Engine in Rust:
//! - Accidental double-send / keyboard-bounce deduplication guard (FNV-1a 64-bit).
//! - Single-pass UTF-8 control/bidi-spoof sanitizer with zero-copy fast path.
//! - Exact Telegram UTF-16 code-unit length counter (4096-unit limit).

use std::sync::Mutex;

const RECENT_RING_SIZE: usize = 16;
const DUPLICATE_WINDOW_MS: i64 = 450;

#[derive(Clone, Copy, Default)]
struct RecentSend {
    peer_id: u64,
    hash: u64,
    time_ms: i64,
}

static RECENT_SENDS: Mutex<([RecentSend; RECENT_RING_SIZE], usize)> =
    Mutex::new(([RecentSend { peer_id: 0, hash: 0, time_ms: 0 }; RECENT_RING_SIZE], 0));

#[inline]
fn fnv1a_64(bytes: &[u8]) -> u64 {
    let mut h: u64 = 0xcbf29ce484222325;
    for &b in bytes {
        h ^= b as u64;
        h = h.wrapping_mul(0x100000001b3);
    }
    h
}

/// Checks whether an identical message to `peer_id` was already sent within 450 ms
/// (protects against keyboard bounce / UI double-Enter). Records the send if allowed.
/// Returns `true` if the send is a duplicate and should be skipped.
pub fn is_duplicate_send(peer_id: u64, text: &[u8], now_ms: i64) -> bool {
    if text.is_empty() || peer_id == 0 {
        return false;
    }
    let hash = fnv1a_64(text);
    let mut guard = match RECENT_SENDS.lock() {
        Ok(g) => g,
        Err(_) => return false,
    };
    let (ring, cursor) = &mut *guard;
    for entry in ring.iter() {
        if entry.peer_id == peer_id
            && entry.hash == hash
            && now_ms >= entry.time_ms
            && (now_ms - entry.time_ms) <= DUPLICATE_WINDOW_MS
        {
            return true;
        }
    }
    ring[*cursor] = RecentSend {
        peer_id,
        hash,
        time_ms: now_ms,
    };
    *cursor = (*cursor + 1) % RECENT_RING_SIZE;
    false
}

#[inline]
fn is_stripped_control(c: char) -> bool {
    matches!(
        c,
        '\0' | '\r'
            | '\u{202A}'..='\u{202E}' // Bidi embedding/override spoofing (RLO etc.)
            | '\u{2066}'..='\u{2069}' // Bidi isolate controls
            | '\u{FEFF}'              // Stray BOM / ZWNBSP
    )
}

/// Sanitizes plain outgoing UTF-8 text.
/// Returns `None` if the input is already clean (zero-copy fast path for C++),
/// or `Some(written_len)` if cleaned text was written into `out`.
pub fn sanitize_outgoing_utf8(input: &str, out: &mut [u8]) -> Option<usize> {
    if !input.chars().any(is_stripped_control) {
        return None;
    }
    let mut pos = 0usize;
    let mut buf = [0u8; 4];
    for ch in input.chars() {
        if is_stripped_control(ch) {
            continue;
        }
        let encoded = ch.encode_utf8(&mut buf).as_bytes();
        if pos + encoded.len() > out.len() {
            return None;
        }
        out[pos..pos + encoded.len()].copy_from_slice(encoded);
        pos += encoded.len();
    }
    Some(pos)
}

/// Counts exact UTF-16 code units (Telegram's 4096-character limit unit).
pub fn utf16_code_units(input: &str) -> usize {
    input.chars().map(char::len_utf16).sum()
}
