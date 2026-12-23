//! HorusGram Spring Physics & Animation Curve Engine in Rust.
//! Powers smooth 60/120 FPS UI easing, bouncy spring transitions, and 3D gift bubble physics.

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct HorusSpringState {
    pub pos: f64,
    pub vel: f64,
    pub settled: i32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct HorusGiftPhysicsState {
    pub drag_x: f64,
    pub drag_y: f64,
    pub vel_x: f64,
    pub vel_y: f64,
    pub hover: f64,
    pub grab: f64,
}

/// Evaluates smooth UI animation curves in Rust.
/// - `0`: easeOutCubic
/// - `1`: easeOutQuint
/// - `2`: easeOutBack (bouncy pop / message send)
/// - `3`: easeInOutSine
/// - `4`: easeOutExpo
pub fn ease_value(curve_id: i32, t: f64) -> f64 {
    let x = t.clamp(0.0, 1.0);
    match curve_id {
        0 => {
            let inv = 1.0 - x;
            1.0 - inv * inv * inv
        }
        1 => {
            let inv = 1.0 - x;
            1.0 - inv * inv * inv * inv * inv
        }
        2 => {
            const C1: f64 = 1.70158;
            const C3: f64 = C1 + 1.0;
            let u = x - 1.0;
            1.0 + C3 * u * u * u + C1 * u * u
        }
        3 => -0.5 * ((std::f64::consts::PI * x).cos() - 1.0),
        4 => {
            if x >= 1.0 {
                1.0
            } else {
                1.0 - 2.0_f64.powf(-10.0 * x)
            }
        }
        _ => x,
    }
}

/// Semi-implicit Euler damped spring step with stability sub-stepping.
pub fn spring_step(
    mut pos: f64,
    mut vel: f64,
    target: f64,
    stiffness: f64,
    damping: f64,
    dt: f64,
) -> HorusSpringState {
    let clamped_dt = dt.clamp(0.0, 0.05);
    let steps = if clamped_dt > 0.016 { 2 } else { 1 };
    let h = clamped_dt / steps as f64;

    for _ in 0..steps {
        let acc = -stiffness * (pos - target) - damping * vel;
        vel += acc * h;
        pos += vel * h;
    }

    let settled = if (pos - target).abs() < 0.05 && vel.abs() < 0.25 {
        pos = target;
        vel = 0.0;
        1
    } else {
        0
    };

    HorusSpringState { pos, vel, settled }
}

/// Steps 2D elastic spring return, hover/grab easing, and soft header wall bounces
/// for an orbiting 3D gift bubble in one native Rust call.
#[allow(clippy::too_many_arguments)]
pub fn step_gift_physics(
    state: HorusGiftPhysicsState,
    is_held: bool,
    is_hovered: bool,
    dt: f64,
    base_cx: f64,
    base_cy: f64,
    min_x: f64,
    max_x: f64,
    min_y: f64,
    max_y: f64,
) -> HorusGiftPhysicsState {
    let dt = dt.clamp(0.0, 0.05);
    let mut out = state;

    // Smooth hover transition.
    let target_hover = if is_hovered { 1.0 } else { 0.0 };
    let hover_step = dt * 9.0;
    if out.hover < target_hover {
        out.hover = (out.hover + hover_step).min(target_hover);
    } else if out.hover > target_hover {
        out.hover = (out.hover - hover_step).max(target_hover);
    }

    if is_held {
        out.grab = (out.grab + dt * 12.0).min(1.0);
        return out;
    }

    out.grab = (out.grab - dt * 4.5).max(0.0);
    let has_offset = out.drag_x.abs() > 0.2 || out.drag_y.abs() > 0.2;
    let has_vel = out.vel_x.abs() > 1.0 || out.vel_y.abs() > 1.0;

    if !has_offset && !has_vel {
        out.drag_x = 0.0;
        out.drag_y = 0.0;
        out.vel_x = 0.0;
        out.vel_y = 0.0;
        return out;
    }

    const SPRING: f64 = 14.0;
    const DAMPING: f64 = 4.6;
    const BOUNCE: f64 = 0.55;

    let ax = -SPRING * out.drag_x - DAMPING * out.vel_x;
    let ay = -SPRING * out.drag_y - DAMPING * out.vel_y;
    out.vel_x += ax * dt;
    out.vel_y += ay * dt;
    out.drag_x += out.vel_x * dt;
    out.drag_y += out.vel_y * dt;

    let mut px = base_cx + out.drag_x;
    let mut py = base_cy + out.drag_y;
    let eff_max_x = max_x.max(min_x);
    let eff_max_y = max_y.max(min_y);

    if px < min_x {
        px = min_x;
        out.vel_x = out.vel_x.abs() * BOUNCE;
    } else if px > eff_max_x {
        px = eff_max_x;
        out.vel_x = -out.vel_x.abs() * BOUNCE;
    }
    if py < min_y {
        py = min_y;
        out.vel_y = out.vel_y.abs() * BOUNCE;
    } else if py > eff_max_y {
        py = eff_max_y;
        out.vel_y = -out.vel_y.abs() * BOUNCE;
    }

    out.drag_x = px - base_cx;
    out.drag_y = py - base_cy;
    out
}
