/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "hoursgram/customization/profile_gifts_3d.h"

#include "ui/painter.h"
#include "styles/style_basic.h"

#include <QtGui/QConicalGradient>
#include <QtGui/QPainterPath>
#include <QtGui/QRadialGradient>

#include <algorithm>
#include <cmath>
#include <vector>

namespace HoursGram::Customization {
namespace {

constexpr auto kTwoPi = 6.28318530717958647692;
constexpr auto kOrbitAngularSpeed = 0.44; // Full 3D revolution ~14.3 s.
constexpr auto kBlobSegments = 28;

[[nodiscard]] QColor BlendColors(
		const QColor &base,
		const QColor &tint,
		float64 tintWeight,
		int alpha) {
	if (!tint.isValid() || tintWeight <= 0.) {
		auto out = base;
		out.setAlpha(std::clamp(alpha, 0, 255));
		return out;
	}
	const auto w = std::clamp(tintWeight, 0., 1.);
	const auto r = int(std::lround(base.red() * (1. - w) + tint.red() * w));
	const auto g = int(std::lround(base.green() * (1. - w) + tint.green() * w));
	const auto b = int(std::lround(base.blue() * (1. - w) + tint.blue() * w));
	return QColor(
		std::clamp(r, 0, 255),
		std::clamp(g, 0, 255),
		std::clamp(b, 0, 255),
		std::clamp(alpha, 0, 255));
}

// Builds a smooth C1-continuous organic liquid soap-bubble contour using
// gentle 2-lobe and 3-lobe harmonic radius modulation.
[[nodiscard]] QPainterPath BuildOrganicBubblePath(
		const QPointF &center,
		float64 radius,
		float64 phase,
		int seed) {
	const auto s1 = float64(seed) * 1.37 + 0.45;
	const auto s2 = float64(seed) * 2.11 + 1.25;
	std::vector<QPointF> pts;
	pts.reserve(kBlobSegments);
	for (auto i = 0; i < kBlobSegments; ++i) {
		const auto theta = (kTwoPi * i) / kBlobSegments;
		const auto deform = 1.0
			+ 0.058 * std::sin(2.0 * theta + phase * 1.12 + s1)
			+ 0.036 * std::cos(3.0 * theta - phase * 0.84 + s2);
		const auto r = radius * deform;
		pts.emplace_back(
			center.x() + r * std::cos(theta),
			center.y() + r * std::sin(theta));
	}
	auto path = QPainterPath();
	const auto mid = [](const QPointF &a, const QPointF &b) {
		return QPointF((a.x() + b.x()) * 0.5, (a.y() + b.y()) * 0.5);
	};
	path.moveTo(mid(pts.back(), pts.front()));
	for (auto i = 0; i < kBlobSegments; ++i) {
		const auto &curr = pts[i];
		const auto &next = pts[(i + 1) % kBlobSegments];
		path.quadTo(curr, mid(curr, next));
	}
	path.closeSubpath();
	return path;
}

} // namespace

GiftOrbLayout ComputeGiftOrbLayout(
		int index,
		int count,
		float64 timeSeconds,
		float64 progress,
		const QRect &userpicRect,
		int topBarWidth,
		float64 hoverAmount) {
	auto out = GiftOrbLayout();
	out.index = index;

	const auto clampedProgress = std::clamp(progress, 0., 1.);
	const auto hover = std::clamp(hoverAmount, 0., 1.);

	const auto acx = userpicRect.x() + userpicRect.width() * 0.5;
	const auto acy = userpicRect.y() + userpicRect.height() * 0.5;
	const auto aw = float64(std::max(1, userpicRect.width()));
	const auto ah = float64(std::max(1, userpicRect.height()));

	const auto safeCount = std::max(1, count);
	const auto baseAngle = (kTwoPi * index) / safeCount;
	const auto angle = baseAngle + timeSeconds * kOrbitAngularSpeed;

	// Horizontal orbit radius fits neatly inside the TopBar with side margin.
	const auto maxRx = std::max(aw * 0.85, topBarWidth * 0.42 - aw * 0.28);
	const auto rx = std::min(aw * 1.24, maxRx);
	const auto ry = ah * 0.40;

	// Give each orb its own gentle orbital inclination and vertical drift so
	// bubbles float in a lively 3D cloud around the avatar instead of one line.
	const auto inclination = 0.26 * std::sin(float64(index) * 2.13 + 0.55);
	const auto bob = ah * 0.055 * std::sin(timeSeconds * 1.35 + index * 1.65);

	const auto xOffset = rx * std::cos(angle);
	const auto z = std::sin(angle); // -1 behind avatar, +1 in front of avatar.
	const auto yOffset = ry * std::sin(angle + 0.34)
		+ inclination * ah * std::cos(angle * 0.5 + index * 0.9)
		+ bob;

	// Perspective depth factor in [0, 1].
	const auto depth = (z + 1.0) * 0.5;
	const auto perspScale = 0.62 + 0.54 * depth;
	const auto hoverBoost = 1.0 + 0.14 * hover;
	const auto scale = perspScale * hoverBoost;

	const auto collapseEase = 1.0 - std::pow(1.0 - clampedProgress, 2.0);
	out.center = QPointF(
		acx + xOffset * collapseEase,
		acy + yOffset * clampedProgress);
	out.z = z;
	out.scale = scale;
	out.opacity = (0.62 + 0.38 * depth) * clampedProgress;

	const auto baseRadius = std::max(22.0, aw * 0.262);
	out.bubbleRadius = baseRadius * scale * (0.40 + 0.60 * clampedProgress);
	out.wobblePhase = timeSeconds * 1.45 + float64(index) * 1.2;
	return out;
}

void PaintGiftBubble3D(
		QPainter &p,
		const GiftOrbLayout &orb,
		const QImage &stickerFrame,
		const QColor &tintCenter,
		const QColor &tintEdge,
		float64 hoverAmount) {
	if (orb.opacity <= 0.01 || orb.bubbleRadius <= 2.0) {
		return;
	}

	const auto hover = std::clamp(hoverAmount, 0., 1.);
	const auto depth = std::clamp((orb.z + 1.0) * 0.5, 0., 1.);
	const auto r = orb.bubbleRadius;
	const auto c = orb.center;

	const auto blob = BuildOrganicBubblePath(c, r, orb.wobblePhase, orb.index);

	p.save();
	auto hq = PainterHighQualityEnabler(p);
	p.setOpacity(orb.opacity);

	// 1. Soft 3D ambient drop shadow (stronger when floating in front of avatar).
	{
		const auto shadowOffset = QPointF(0., r * 0.12);
		const auto shadowRadius = r * 1.18;
		auto shadowGrad = QRadialGradient(c + shadowOffset, shadowRadius);
		const auto shadowAlpha = int(std::lround(26. + 46. * depth + 18. * hover));
		shadowGrad.setColorAt(0.0, QColor(8, 6, 18, shadowAlpha));
		shadowGrad.setColorAt(0.68, QColor(12, 8, 24, shadowAlpha / 2));
		shadowGrad.setColorAt(1.0, QColor(0, 0, 0, 0));
		p.setPen(Qt::NoPen);
		p.setBrush(shadowGrad);
		p.drawEllipse(c + shadowOffset, shadowRadius, shadowRadius * 0.94);
	}

	// 2. Iridescent liquid-glass soap-bubble body clipped inside organic contour.
	p.save();
	p.setClipPath(blob);

	// Translucent periwinkle/lavender core blended subtly with the gift's tint.
	{
		const auto coreCenter = QPointF(c.x() - r * 0.14, c.y() - r * 0.16);
		auto bodyGrad = QRadialGradient(coreCenter, r * 1.16);
		bodyGrad.setColorAt(
			0.0,
			BlendColors(QColor(118, 134, 255), tintCenter, 0.22, 118));
		bodyGrad.setColorAt(
			0.56,
			BlendColors(QColor(148, 120, 255), tintEdge, 0.20, 148));
		bodyGrad.setColorAt(
			0.86,
			BlendColors(QColor(218, 158, 232), tintCenter, 0.15, 188));
		bodyGrad.setColorAt(
			1.0,
			QColor(255, 212, 176, 215));
		p.setPen(Qt::NoPen);
		p.setBrush(bodyGrad);
		p.drawPath(blob);
	}

	// Thin-film iridescent rim sweep (gold / peach / magenta / cyan / violet).
	{
		const auto angleDeg = std::fmod(
			orb.wobblePhase * 22.0 + orb.index * 57.0,
			360.0);
		auto irid = QConicalGradient(c, angleDeg);
		const auto filmAlpha = int(std::lround(145. + 45. * depth + 35. * hover));
		irid.setColorAt(0.00, QColor(255, 214, 130, filmAlpha));
		irid.setColorAt(0.20, QColor(255, 136, 192, filmAlpha));
		irid.setColorAt(0.45, QColor(146, 124, 255, filmAlpha));
		irid.setColorAt(0.70, QColor(126, 206, 255, filmAlpha));
		irid.setColorAt(0.88, QColor(255, 224, 152, filmAlpha));
		irid.setColorAt(1.00, QColor(255, 214, 130, filmAlpha));

		auto innerRimPen = QPen(QBrush(irid), std::max(3.5, r * 0.24));
		innerRimPen.setJoinStyle(Qt::RoundJoin);
		p.setPen(innerRimPen);
		p.setBrush(Qt::NoBrush);
		p.drawPath(blob);
	}

	// Soft top-left specular crescent highlight for spherical glass volume.
	{
		const auto specCenter = QPointF(c.x() - r * 0.28, c.y() - r * 0.34);
		auto specGrad = QRadialGradient(specCenter, r * 0.62);
		specGrad.setColorAt(0.0, QColor(255, 252, 244, 178));
		specGrad.setColorAt(0.45, QColor(255, 240, 220, 72));
		specGrad.setColorAt(1.0, QColor(255, 255, 255, 0));
		p.setPen(Qt::NoPen);
		p.setBrush(specGrad);
		p.drawEllipse(specCenter, r * 0.56, r * 0.42);
	}

	// Warm bottom-right internal refraction bounce glow.
	{
		const auto bounceCenter = QPointF(c.x() + r * 0.28, c.y() + r * 0.34);
		auto bounceGrad = QRadialGradient(bounceCenter, r * 0.58);
		bounceGrad.setColorAt(0.0, QColor(255, 196, 146, 118));
		bounceGrad.setColorAt(0.55, QColor(255, 150, 200, 48));
		bounceGrad.setColorAt(1.0, QColor(255, 180, 150, 0));
		p.setPen(Qt::NoPen);
		p.setBrush(bounceGrad);
		p.drawEllipse(bounceCenter, r * 0.54, r * 0.44);
	}

	// Tiny sparkling stardust specks inside the bubble glass.
	{
		p.setPen(Qt::NoPen);
		for (auto s = 0; s < 4; ++s) {
			const auto sa = orb.wobblePhase * 0.35 + orb.index * 1.9 + s * 1.57;
			const auto sr = r * (0.48 + 0.24 * ((s % 2 == 0) ? 1.0 : 0.65));
			const auto sx = c.x() + sr * std::cos(sa);
			const auto sy = c.y() + sr * std::sin(sa);
			const auto twinkle = 0.45 + 0.55 * std::sin(orb.wobblePhase * 2.1 + s * 2.3);
			const auto dotR = std::max(0.9, r * 0.036 * (0.8 + 0.4 * twinkle));
			p.setBrush(QColor(255, 246, 225, int(std::lround(165. * twinkle))));
			p.drawEllipse(QPointF(sx, sy), dotR, dotR);
		}
	}

	// 3. Gift sticker rendered smoothly inside the 3D glass orb.
	if (!stickerFrame.isNull()) {
		const auto stickerSide = r * 1.18;
		const auto stickerRect = QRectF(
			c.x() - stickerSide * 0.5,
			c.y() - stickerSide * 0.5,
			stickerSide,
			stickerSide);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);
		p.drawImage(stickerRect, stickerFrame);
	}

	// Subtle top glass glaze over the sticker so it feels encased inside glass.
	{
		const auto glazeCenter = QPointF(c.x() - r * 0.22, c.y() - r * 0.32);
		auto glaze = QRadialGradient(glazeCenter, r * 0.72);
		glaze.setColorAt(0.0, QColor(255, 255, 255, 58 + int(24. * hover)));
		glaze.setColorAt(0.5, QColor(255, 245, 235, 16));
		glaze.setColorAt(1.0, QColor(255, 255, 255, 0));
		p.setPen(Qt::NoPen);
		p.setBrush(glaze);
		p.drawEllipse(glazeCenter, r * 0.62, r * 0.42);
	}

	p.restore(); // End clipPath.

	// 4. Crisp outer pearlescent glass rim outline.
	{
		const auto rimAngle = std::fmod(
			orb.wobblePhase * 22.0 + orb.index * 57.0 + 40.0,
			360.0);
		auto rimGrad = QConicalGradient(c, rimAngle);
		const auto rimAlpha = int(std::lround(170. + 55. * depth + 30. * hover));
		rimGrad.setColorAt(0.00, QColor(255, 232, 185, rimAlpha));
		rimGrad.setColorAt(0.28, QColor(255, 175, 215, rimAlpha));
		rimGrad.setColorAt(0.55, QColor(180, 170, 255, rimAlpha));
		rimGrad.setColorAt(0.80, QColor(175, 230, 255, rimAlpha));
		rimGrad.setColorAt(1.00, QColor(255, 232, 185, rimAlpha));
		auto pen = QPen(QBrush(rimGrad), 1.25 + 0.65 * hover);
		pen.setJoinStyle(Qt::RoundJoin);
		p.setPen(pen);
		p.setBrush(Qt::NoBrush);
		p.drawPath(blob);
	}

	p.restore();
}

void PaintGiftTooltip3D(
		QPainter &p,
		const GiftOrbLayout &orb,
		const QString &label,
		const QRect &bounds,
		float64 hoverAmount) {
	const auto alpha = std::clamp(hoverAmount, 0., 1.) * orb.opacity;
	if (alpha <= 0.04 || label.isEmpty()) {
		return;
	}

	p.save();
	auto hq = PainterHighQualityEnabler(p);
	p.setOpacity(alpha);

	const auto &font = st::semiboldFont;
	p.setFont(font);

	const auto textW = float64(font->width(label));
	const auto padX = float64(style::ConvertScale(9));
	const auto padY = float64(style::ConvertScale(4));
	const auto pillW = textW + padX * 2.;
	const auto pillH = float64(font->height) + padY * 2.;

	const auto margin = float64(style::ConvertScale(8));
	auto x = orb.center.x() - pillW * 0.5;
	x = std::clamp(
		x,
		bounds.left() + margin,
		std::max(bounds.left() + margin, bounds.right() - margin - pillW));

	auto y = orb.center.y() + orb.bubbleRadius + style::ConvertScale(6);
	if (y + pillH > bounds.bottom() - margin) {
		y = orb.center.y() - orb.bubbleRadius - pillH - style::ConvertScale(6);
	}
	y = std::clamp(
		y,
		bounds.top() + margin,
		std::max(bounds.top() + margin, bounds.bottom() - margin - pillH));

	const auto rect = QRectF(x, y, pillW, pillH);
	const auto radius = pillH * 0.5;

	p.setPen(QPen(QColor(255, 255, 255, 52), 1.0));
	p.setBrush(QColor(18, 19, 24, 224));
	p.drawRoundedRect(rect, radius, radius);

	p.setPen(QColor(248, 249, 252, 245));
	p.drawText(rect, Qt::AlignCenter, label);

	p.restore();
}

} // namespace HoursGram::Customization
