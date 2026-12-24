/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QString>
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

struct SpringStateC {
	double pos = 0.;
	double vel = 0.;
	int32_t settled = 0;
};

struct GiftPhysicsStateC {
	double dragX = 0.;
	double dragY = 0.;
	double velX = 0.;
	double velY = 0.;
	double hover = 0.;
	double grab = 0.;
};

[[nodiscard]] bool IsLoaded();

// Fast 3-pass sliding-window Gaussian-equivalent blur in Rust (zero per-frame allocs).
[[nodiscard]] bool BlurInPlace(QImage &image, int radius);

// Fused saturation boost + fast blur for frosted glass media backdrops.
[[nodiscard]] bool PrepareGlassBackdrop(
	QImage &image,
	float saturation,
	int blurRadius);

// Single-pass analytical SDF renderer for Graphite frosted-glass panels.
[[nodiscard]] bool RenderGlassPanel(
	QImage &targetArgb32Premul,
	float radiusPx,
	const QColor &tint,
	float strength,
	float borderPx);

// Fast strided dominant cover accent extraction in Rust.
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

// Smooth UI animation curves in Rust (0=Cubic, 1=Quint, 2=Back, 3=Sine, 4=Expo).
[[nodiscard]] double Ease(int curveId, double t);

// 1D damped spring integrator in Rust.
[[nodiscard]] bool SpringStep(
	double pos,
	double vel,
	double target,
	double stiffness,
	double damping,
	double dt,
	SpringStateC &out);

// 2D spring + momentum + soft wall-bounce physics step for 3D profile gifts.
[[nodiscard]] bool StepGiftPhysics(
	GiftPhysicsStateC &state,
	bool isHeld,
	bool isHovered,
	double dt,
	double baseCx,
	double baseCy,
	double minX,
	double maxX,
	double minY,
	double maxY);

// Outgoing message deduplication guard (detects accidental <450ms double-send bounce).
[[nodiscard]] bool CheckDuplicateSend(
	uint64_t peerId,
	const QString &text,
	int64_t nowMs);

// Sanitizes plain outgoing text (strips dangerous bidi-spoof/control chars; zero-copy when clean).
bool SanitizeOutgoingText(QString &text);

// Exact Telegram UTF-16 code-unit length counter.
[[nodiscard]] int Utf16Len(const QString &text);

// Mini Apps WebView Rust Engine (session lifecycle, URL firewall, IPC rate-limiter & cleanup).
[[nodiscard]] uint64_t WebviewSessionOpen(int64_t nowMs);
void WebviewSessionClose(uint64_t sessionId);
[[nodiscard]] bool WebviewCheckNavigation(
	uint64_t sessionId,
	const QString &url,
	bool isExternalLink);
// Returns 0=OK, 1=size invalid, 2=malformed/depth bomb, 3=rate limited.
[[nodiscard]] int WebviewValidateIpc(
	uint64_t sessionId,
	const QByteArray &payload,
	int64_t nowMs);
[[nodiscard]] QByteArray WebviewMemoryCleanupJs();
[[nodiscard]] QByteArray WebviewGraphiteCssJs();

} // namespace HoursGram::Rust
