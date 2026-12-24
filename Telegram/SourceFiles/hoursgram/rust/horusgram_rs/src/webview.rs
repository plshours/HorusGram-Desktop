//! HorusGram Rust Mini Apps WebView Engine:
//! - Session lifecycle & active instance registry (`session_open` / `session_close`).
//! - Fast URL & navigation firewall (blocks dangerous schemes, credential-spoofing, SSRF pivots).
//! - Fast IPC pre-validator, JSON depth-bomb guard, and per-session flood rate-limiter.
//! - Memory reclamation JS payload & Graphite scrollbar polish JS payload.

use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::Mutex;

const MAX_SESSIONS: usize = 32;
const MAX_IPC_BYTES: usize = 256 * 1024;
const MAX_JSON_DEPTH: i32 = 32;
// Token bucket: burst of 80 IPC events, refills 60 events/sec (plenty for games/UI, stops DoS floods).
const BUCKET_CAPACITY: f64 = 80.0;
const BUCKET_REFILL_PER_MS: f64 = 60.0 / 1000.0;

static NEXT_SESSION_ID: AtomicU64 = AtomicU64::new(1);

#[derive(Clone, Copy, Default)]
struct SessionSlot {
    id: u64,
    tokens: f64,
    last_ms: i64,
    total_ipc: u64,
    blocked_ipc: u64,
    blocked_nav: u64,
}

static SESSIONS: Mutex<[SessionSlot; MAX_SESSIONS]> =
    Mutex::new([SessionSlot {
        id: 0,
        tokens: 0.0,
        last_ms: 0,
        total_ipc: 0,
        blocked_ipc: 0,
        blocked_nav: 0,
    }; MAX_SESSIONS]);

/// Opens a tracked Mini App WebView session and returns a unique non-zero session ID.
pub fn session_open(now_ms: i64) -> u64 {
    let id = NEXT_SESSION_ID.fetch_add(1, Ordering::Relaxed);
    if let Ok(mut table) = SESSIONS.lock() {
        let mut target = 0usize;
        let mut oldest = i64::MAX;
        for (i, slot) in table.iter().enumerate() {
            if slot.id == 0 {
                target = i;
                break;
            }
            if slot.last_ms < oldest {
                oldest = slot.last_ms;
                target = i;
            }
        }
        table[target] = SessionSlot {
            id,
            tokens: BUCKET_CAPACITY,
            last_ms: now_ms,
            total_ipc: 0,
            blocked_ipc: 0,
            blocked_nav: 0,
        };
    }
    id
}

/// Closes a Mini App WebView session and frees its tracking slot.
pub fn session_close(session_id: u64) {
    if session_id == 0 {
        return;
    }
    if let Ok(mut table) = SESSIONS.lock() {
        for slot in table.iter_mut() {
            if slot.id == session_id {
                *slot = SessionSlot::default();
                break;
            }
        }
    }
}

/// Validates a Mini App URL before navigation or external link opening.
/// `is_external_link`: true for `web_app_open_link`, false for in-webview navigation.
/// Returns `true` if allowed, `false` if blocked.
pub fn check_navigation(session_id: u64, url: &str, is_external_link: bool) -> bool {
    let trimmed = url.trim();
    if trimmed.is_empty() || trimmed.len() > 8192 {
        record_blocked_nav(session_id);
        return false;
    }

    // Reject control characters / CR / LF / NUL / bidi spoofing inside URLs.
    if trimmed.chars().any(|c| {
        c.is_control()
            || matches!(c, '\u{202A}'..='\u{202E}' | '\u{2066}'..='\u{2069}')
    }) {
        record_blocked_nav(session_id);
        return false;
    }

    // Reject Windows UNC paths.
    if trimmed.starts_with("\\\\") {
        record_blocked_nav(session_id);
        return false;
    }

    let lower = trimmed.to_ascii_lowercase();

    // Allow blank page used for teardown/reset (only for internal navigation).
    if lower == "about:blank" || lower == "about:srcdoc" {
        return !is_external_link;
    }

    // Extract scheme cleanly.
    let colon = match lower.find(':') {
        Some(i) if i > 0 => i,
        _ => {
            record_blocked_nav(session_id);
            return false;
        }
    };
    let scheme = &lower[..colon];

    // Hard-block dangerous / code-execution / local-file schemes.
    let allowed_scheme = if is_external_link {
        matches!(scheme, "https" | "http" | "tg" | "ton" | "mailto" | "tel")
    } else {
        matches!(scheme, "https" | "http" | "tg" | "ton" | "blob" | "mailto")
    };
    if !allowed_scheme {
        record_blocked_nav(session_id);
        return false;
    }

    // For HTTP(S), inspect authority for credential spoofing and SSRF pivots.
    if scheme == "http" || scheme == "https" {
        let rest = &lower[colon + 1..];
        if !rest.starts_with("//") {
            record_blocked_nav(session_id);
            return false;
        }
        let after_slashes = &rest[2..];
        let auth_end = after_slashes
            .find(|c| c == '/' || c == '?' || c == '#' || c == '\\')
            .unwrap_or(after_slashes.len());
        let authority = &after_slashes[..auth_end];
        // Reject backslash authority confusion (`https://evil.com\@bank.com` or `https://127.0.0.1\x`).
        if authority.is_empty() || after_slashes[..auth_end].contains('\\') {
            record_blocked_nav(session_id);
            return false;
        }
        if after_slashes.as_bytes().get(auth_end) == Some(&b'\\') {
            record_blocked_nav(session_id);
            return false;
        }
        // Reject embedded user:pass@ phish/credential spoofing URLs.
        if authority.contains('@') {
            record_blocked_nav(session_id);
            return false;
        }
        // Extract host (strip port, preserve IPv6 brackets, strip trailing DNS dot).
        let raw_host = if authority.starts_with('[') {
            authority
                .find(']')
                .map(|end| &authority[..=end])
                .unwrap_or(authority)
        } else {
            authority.split(':').next().unwrap_or(authority)
        };
        let host = raw_host.trim_end_matches('.');
        if host.is_empty() {
            record_blocked_nav(session_id);
            return false;
        }
        // Always block cloud metadata endpoints (even on internal navigation).
        if host == "169.254.169.254"
            || host.starts_with("169.254.")
            || host == "metadata.google.internal"
            || host == "metadata.goog"
        {
            record_blocked_nav(session_id);
            return false;
        }
        // Block loopback, local mDNS, IPv6-mapped loopback/private, and obfuscated integer/hex/octal IPs on external links.
        if is_external_link && is_local_or_obfuscated_host(host) {
            record_blocked_nav(session_id);
            return false;
        }
    }

    true
}

fn is_local_or_obfuscated_host(host: &str) -> bool {
    if host == "localhost"
        || host.ends_with(".localhost")
        || host.ends_with(".local")
        || host.starts_with("127.")
        || host.starts_with("0.")
        || host == "0"
    {
        return true;
    }
    // IPv6 loopback, mapped IPv4 (`::ffff:127.0.0.1`), link-local (`fe80:`), ULA (`fc`/`fd`).
    if host.starts_with('[') && host.ends_with(']') {
        let inner = &host[1..host.len() - 1];
        if inner == "::1"
            || inner == "::"
            || inner == "0:0:0:0:0:0:0:1"
            || inner.starts_with("::ffff:")
            || inner.starts_with("0:0:0:0:0:ffff:")
            || inner.starts_with("fe80:")
            || inner.starts_with("fc")
            || inner.starts_with("fd")
        {
            return true;
        }
    }
    // Pure decimal / hex single-label IP obfuscation (e.g. `2130706433`, `0x7f000001`).
    if !host.contains('.') {
        if host.starts_with("0x") || host.bytes().all(|b| b.is_ascii_digit()) {
            return true;
        }
    } else {
        // Dotted octal/hex IPv4 obfuscation (e.g. `0177.0.0.1`, `0x7f.0.0.1`).
        let mut all_numeric_parts = true;
        let mut has_obfuscated_radix = false;
        for part in host.split('.') {
            if part.is_empty() {
                all_numeric_parts = false;
                break;
            }
            if part.starts_with("0x")
                && part.len() > 2
                && part[2..].bytes().all(|b| b.is_ascii_hexdigit())
            {
                has_obfuscated_radix = true;
            } else if part.len() > 1
                && part.starts_with('0')
                && part.bytes().all(|b| matches!(b, b'0'..=b'7'))
            {
                has_obfuscated_radix = true;
            } else if !part.bytes().all(|b| b.is_ascii_digit()) {
                all_numeric_parts = false;
                break;
            }
        }
        if all_numeric_parts && has_obfuscated_radix {
            return true;
        }
    }
    false
}

fn record_blocked_nav(session_id: u64) {
    if session_id == 0 {
        return;
    }
    if let Ok(mut table) = SESSIONS.lock() {
        for slot in table.iter_mut() {
            if slot.id == session_id {
                slot.blocked_nav = slot.blocked_nav.saturating_add(1);
                break;
            }
        }
    }
}

/// Fast pre-validator & flood rate-limiter for JS->Native Mini App IPC JSON payloads.
/// Returns:
/// - `0`: OK (allow)
/// - `1`: Payload empty or exceeds limit
/// - `2`: Malformed JSON or excessive nesting depth (DoS protection)
/// - `3`: Rate limit exceeded (IPC flood protection)
pub fn validate_ipc(session_id: u64, payload: &[u8], now_ms: i64) -> i32 {
    if payload.is_empty() || payload.len() > MAX_IPC_BYTES {
        return 1;
    }

    // 1. Token-bucket rate limit per session.
    if session_id != 0 {
        if let Ok(mut table) = SESSIONS.lock() {
            for slot in table.iter_mut() {
                if slot.id == session_id {
                    let elapsed = (now_ms - slot.last_ms).max(0) as f64;
                    slot.last_ms = now_ms;
                    slot.tokens = (slot.tokens + elapsed * BUCKET_REFILL_PER_MS).min(BUCKET_CAPACITY);
                    slot.total_ipc = slot.total_ipc.saturating_add(1);
                    if slot.tokens < 1.0 {
                        slot.blocked_ipc = slot.blocked_ipc.saturating_add(1);
                        return 3;
                    }
                    slot.tokens -= 1.0;
                    break;
                }
            }
        }
    }

    // 2. Single-pass structural JSON depth & balance pre-check before Qt allocates QJsonDocument.
    let mut depth = 0i32;
    let mut in_string = false;
    let mut escaped = false;
    let mut saw_container = false;

    for &b in payload {
        if in_string {
            if escaped {
                escaped = false;
            } else if b == b'\\' {
                escaped = true;
            } else if b == b'"' {
                in_string = false;
            }
            continue;
        }
        match b {
            b'"' => in_string = true,
            b'{' | b'[' => {
                saw_container = true;
                depth += 1;
                if depth > MAX_JSON_DEPTH {
                    return 2;
                }
            }
            b'}' | b']' => {
                depth -= 1;
                if depth < 0 {
                    return 2;
                }
            }
            0 => return 2,
            _ => {}
        }
    }

    if in_string || depth != 0 || !saw_container {
        return 2;
    }

    0
}

/// JS snippet injected right before closing a Mini App to immediately release WebGL,
/// Canvas, audio/video elements, and DOM trees so WebView2 / WKWebView / WebKitGTK drop RAM.
pub const MEMORY_CLEANUP_JS: &[u8] = br#"(function(){try{document.querySelectorAll('video,audio').forEach(function(m){try{m.pause();m.removeAttribute('src');m.load();}catch(e){}});document.querySelectorAll('canvas').forEach(function(c){try{var g=c.getContext('webgl2')||c.getContext('webgl');if(g&&g.getExtension){var ext=g.getExtension('WEBGL_lose_context');if(ext)ext.loseContext();}c.width=0;c.height=0;}catch(e){}});if(document.body){document.body.innerHTML='';}}catch(e){}})();"#;

/// Subtle HorusGram Graphite scrollbar & overscroll CSS injector for Mini Apps.
pub const GRAPHITE_POLISH_JS: &[u8] = br#"(function(){try{if(document.getElementById('hg-graphite-wv'))return;var s=document.createElement('style');s.id='hg-graphite-wv';s.textContent='html,body{overscroll-behavior:none!important;}::-webkit-scrollbar{width:6px;height:6px;}::-webkit-scrollbar-track{background:transparent;}::-webkit-scrollbar-thumb{background:rgba(255,255,255,0.18);border-radius:999px;}::-webkit-scrollbar-thumb:hover{background:rgba(255,255,255,0.32);}';(document.head||document.documentElement).appendChild(s);}catch(e){}})();"#;
