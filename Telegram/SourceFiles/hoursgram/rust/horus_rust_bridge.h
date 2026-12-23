/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <QtGui/QColor>
#include <QtGui/QImage>

#include <cstdint>
#include <optional>

namespace HoursGram::Rust {

struct GiftOrbLayoutC {
	int32_t index = 0;
	double centerX = 0.;
	double centerY = 0.;
	double z = 0.;
	double scale = 1.;
	double bubbleRadius = 24.;
	double opacity = 1.;
	double wobblePhase = 0.;
};

[[nodiscard]] bool IsLoaded();

// Fast 3-pass sliding-window Gaussian-equivalent blur in Rust (zero per-frame allocs).
// Returns true if processed by horusgram_rs, false if caller should fall back to C++.
[[nodiscard]] bool BlurInPlace(QImage &image, int radius);

// Fast strided dominant cover accent extraction in Rust.
// Returns std::nullopt only if horusgram_rs is not loaded (caller falls back to C++).
[[nodiscard]] std::optional<QColor> ExtractCoverTint(const QImage &image);

// 3D orbital gift layout & perspective projection in Rust.
[[nodiscard]] bool ComputeGiftOrb(
	int index,
	int count,
	double orbitAngle,
	double pitch,
	double wobbleTime,
	double progress,
	double userpicX,
	double userpicY,
	double userpicW,
	double userpicH,
	double topBarWidth,
	double hoverAmount,
	double dragDx,
	double dragDy,
	double grabStrength,
	GiftOrbLayoutC &out);

// Single-pass fused SDF liquid-glass soap bubble renderer in Rust.
[[nodiscard]] bool RenderGiftBubble(
	QImage &targetArgb32Premul,
	float radiusPx,
	float wobblePhase,
	int seed,
	float depth,
	float hover,
	const QColor &coreColor,
	const QColor &edgeColor,
	bool hasGiftBg);

} // namespace HoursGram::Rust
