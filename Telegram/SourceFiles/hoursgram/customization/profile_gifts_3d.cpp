/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "hoursgram/customization/profile_gifts_3d.h"

#include "hoursgram/rust/horus_rust_bridge.h"
#include "ui/painter.h"
#include "styles/style_basic.h"

#include <QtGui/QConicalGradient>
#include <QtGui/QFontMetricsF>
#include <QtGui/QPaintDevice>
#include <QtGui/QPainterPath>
#include <QtGui/QRadialGradient>

#include <algorithm>
#include <cmath>
#include <vector>

namespace HoursGram::Customization {
namespace {

constexpr auto kTwoPi = 6.28318530717958647692;
constexpr auto kBlobSegments = 28;

[[nodiscard]] QColor MixWithWhite(
		const QColor &c,
		float64 whiteAmount,
		int alpha) {
	const auto w = std::clamp(whiteAmount, 0., 1.);
	const auto r = int(std::lround(c.red() + (255. - c.red()) * w));
	const auto g = int(std::lround(c.green() + (255. - c.green()) * w));
	const auto b = int(std::lround(c.blue() + (255. - c.blue()) * w));
	return QColor(
		std::clamp(r, 0, 255),
		std::clamp(g, 0, 255),
		std::clamp(b, 0, 255),
		std::clamp(alpha, 0, 255));
}

[[nodiscard]] QColor MixColors(
		const QColor &a,
		const QColor &b,
		float64 t,
		int alpha) {
	const auto w = std::clamp(t, 0., 1.);
	const auto r = int(std::lround(a.red() * (1. - w) + b.red() * w));
	const auto g = int(std::lround(a.green() * (1. - w) + b.green() * w));
	const auto bl = int(std::lround(a.blue() * (1. - w) + b.blue() * w));
	return QColor(
		std::clamp(r, 0, 255),
		std::clamp(g, 0, 255),
		std::clamp(bl, 0, 255),
		std::clamp(alpha, 0, 255));
}

// Shifts hue slightly for a subtle glass iridescence that still stays faithful
// to the gift's own backdrop color palette.
[[nodiscard]] QColor ShiftHueSoft(
		const QColor &c,
		int hueDeltaDeg,
		float64 lighten,
		int alpha) {
	auto h = 0;
	auto s = 0;
	auto l = 0;
	c.getHsl(&h, &s, &l);
	if (h < 0) {
		return MixWithWhite(c, lighten, alpha);
	}
	const auto nh = (h + hueDeltaDeg + 360) % 360;
	const auto ns = std::clamp(int(std::lround(s * 1.08)), 30, 255);
	const auto nl = std::clamp(
		int(std::lround(l + (255. - l) * std::clamp(lighten, 0., 1.))),
		40,
		245);
	return QColor::fromHsl(nh, ns, nl, std::clamp(alpha, 0, 255));
}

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
			+ 0.052 * std::sin(2.0 * theta + phase * 1.12 + s1)
			+ 0.032 * std::cos(3.0 * theta - phase * 0.84 + s2);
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

[[nodiscard]] QFont TooltipFont() {
	auto font = QFont(st::semiboldFont->f);
	font.setPixelSize(style::ConvertScale(11));
	return font;
}

} // namespace

GiftOrbLayout ComputeGiftOrbLayout(
		int index,
		int count,
		float64 orbitAngle,
		float64 pitch,
		float64 wobbleTime,
		float64 progress,
		const QRect &userpicRect,
		int topBarWidth,
		float64 hoverAmount,
		const QPointF &dragOffset,
		float64 grabStrength) {
	HoursGram::Rust::GiftOrbLayoutC rustOut;
	if (HoursGram::Rust::ComputeGiftOrb(
			index,
			count,
			orbitAngle,
			pitch,
			wobbleTime,
			progress,
			double(userpicRect.x()),
			double(userpicRect.y()),
			double(userpicRect.width()),
			double(userpicRect.height()),
			double(topBarWidth),
			hoverAmount,
			dragOffset.x(),
			dragOffset.y(),
			grabStrength,
			rustOut)) {
		auto out = GiftOrbLayout();
		out.index = rustOut.index;
		out.center = QPointF(rustOut.centerX, rustOut.centerY);
		out.z = rustOut.z;
		out.scale = rustOut.scale;
		out.bubbleRadius = rustOut.bubbleRadius;
		out.opacity = rustOut.opacity;
		out.wobblePhase = rustOut.wobblePhase;
		return out;
	}
	auto out = GiftOrbLayout();
	out.index = index;

	const auto clampedProgress = std::clamp(progress, 0., 1.);
	const auto hover = std::clamp(hoverAmount, 0., 1.);
	const auto grab = std::clamp(grabStrength, 0., 1.);
	const auto clampedPitch = std::clamp(pitch, -0.75, 0.75);

	const auto acx = userpicRect.x() + userpicRect.width() * 0.5;
	const auto acy = userpicRect.y() + userpicRect.height() * 0.46;
	const auto aw = float64(std::max(1, userpicRect.width()));
	const auto ah = float64(std::max(1, userpicRect.height()));

	const auto safeCount = std::max(1, count);
	const auto baseAngle = (kTwoPi * index) / safeCount;
	const auto angle = baseAngle + orbitAngle;

	const auto maxRx = std::max(aw * 0.88, topBarWidth * 0.42 - aw * 0.24);
	const auto rx = std::min(aw * 1.22, maxRx);
	const auto ry = ah * 0.33;

	// Per-gift gentle inclination so orbs form a lively 3D ring around the avatar.
	const auto inclination = 0.21 * std::sin(float64(index) * 2.13 + 0.55);
	const auto bob = ah * 0.044 * std::sin(wobbleTime * 1.35 + index * 1.65);

	const auto xOffset = rx * std::cos(angle);
	const auto rawZ = std::sin(angle);
	const auto rawY = ry * std::sin(angle + 0.30)
		+ inclination * ah * std::cos(angle * 0.5 + index * 0.9)
		+ bob;

	// Apply interactive vertical 3D pitch rotation around the X axis.
	const auto cosP = std::cos(clampedPitch);
	const auto sinP = std::sin(clampedPitch);
	const auto yOffset = rawY * cosP + (rawZ * ah * 0.36) * sinP;
	const auto orbitZ = std::clamp(rawZ * cosP - (rawY / std::max(1., ah * 0.45)) * sinP, -1., 1.);
	// When grabbed by the user, smoothly pull the individual bubble to the front.
	const auto z = orbitZ * (1.0 - grab) + 1.0 * grab;

	const auto depth = (z + 1.0) * 0.5;
	const auto perspScale = 0.64 + 0.48 * depth;
	const auto hoverBoost = 1.0 + 0.11 * hover + 0.10 * grab;
	const auto scale = perspScale * hoverBoost;

	const auto collapseEase = 1.0 - std::pow(1.0 - clampedProgress, 2.0);
	const auto baseRadius = std::max(19.0, aw * 0.232);
	out.bubbleRadius = baseRadius * scale * (0.40 + 0.60 * clampedProgress);

	// Keep orbital base above the profile name below the avatar.
	const auto maxCenterY = userpicRect.bottom() - out.bubbleRadius * 0.12;
	const auto minCenterY = std::max(out.bubbleRadius + 4., float64(userpicRect.top()) - ah * 0.20);
	const auto baseY = std::clamp(
		acy + yOffset * clampedProgress,
		minCenterY,
		std::max(minCenterY, maxCenterY));

	out.center = QPointF(
		acx + xOffset * collapseEase + dragOffset.x() * clampedProgress,
		baseY + dragOffset.y() * clampedProgress);
	out.z = z;
	out.scale = scale;
	out.opacity = (0.66 + 0.34 * depth) * clampedProgress;
	out.wobblePhase = wobbleTime * 1.45 + float64(index) * 1.2;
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

	const auto hasGiftBg = tintCenter.isValid() || tintEdge.isValid();
	const auto coreBase = tintCenter.isValid()
		? tintCenter
		: (tintEdge.isValid() ? tintEdge : QColor(120, 134, 255));
	const auto edgeBase = tintEdge.isValid()
		? tintEdge
		: (tintCenter.isValid() ? tintCenter.darker(135) : QColor(155, 118, 255));

	// Fast single-pass fused SDF renderer in horusgram_rs (replaces 7 QPainter
	// gradient + clip passes per bubble with 1 zero-alloc Rust raster pass).
	if (HoursGram::Rust::IsLoaded()) {
		const auto dpr = p.device() ? std::clamp(p.device()->devicePixelRatioF(), 1.0, 3.0) : 1.0;
		const auto logicalHalf = std::ceil(r * 1.38) + 2.0;
		const auto pixelSide = std::clamp(
			int(std::ceil(logicalHalf * 2.0 * dpr)),
			16,
			512);
		thread_local QImage rustBuf;
		if (rustBuf.width() != pixelSide
			|| rustBuf.height() != pixelSide
			|| rustBuf.format() != QImage::Format_ARGB32_Premultiplied) {
			rustBuf = QImage(
				pixelSide,
				pixelSide,
				QImage::Format_ARGB32_Premultiplied);
		} else {
			rustBuf.detach();
		}
		if (HoursGram::Rust::RenderGiftBubble(
				rustBuf,
				float(r * dpr),
				float(orb.wobblePhase),
				orb.index,
				float(depth),
				float(hover),
				coreBase,
				edgeBase,
				hasGiftBg)) {
			p.save();
			auto hq = PainterHighQualityEnabler(p);
			p.setOpacity(orb.opacity);
			const auto targetRect = QRectF(
				c.x() - logicalHalf,
				c.y() - logicalHalf,
				logicalHalf * 2.0,
				logicalHalf * 2.0);
			p.setRenderHint(QPainter::SmoothPixmapTransform, true);
			p.drawImage(targetRect, rustBuf);
			if (!stickerFrame.isNull()) {
				const auto stickerSide = r * 1.24;
				const auto stickerRect = QRectF(
					c.x() - stickerSide * 0.5,
					c.y() - stickerSide * 0.5,
					stickerSide,
					stickerSide);
				p.drawImage(stickerRect, stickerFrame);
			}
			// Light front glass glaze over the sticker so it sits inside the bubble.
			const auto glazeCenter = QPointF(c.x() - r * 0.24, c.y() - r * 0.34);
			auto glaze = QRadialGradient(glazeCenter, r * 0.66);
			glaze.setColorAt(0.0, QColor(255, 255, 255, 48 + int(22. * hover)));
			glaze.setColorAt(0.5, QColor(255, 255, 255, 12));
			glaze.setColorAt(1.0, QColor(255, 255, 255, 0));
			p.setPen(Qt::NoPen);
			p.setBrush(glaze);
			p.drawEllipse(glazeCenter, r * 0.58, r * 0.38);
			p.restore();
			return;
		}
	}

	const auto blob = BuildOrganicBubblePath(c, r, orb.wobblePhase, orb.index);

	p.save();
	auto hq = PainterHighQualityEnabler(p);
	p.setOpacity(orb.opacity);

	// 1. Soft 3D ambient drop shadow (stronger when floating in front of avatar).
	{
		const auto shadowOffset = QPointF(0., r * 0.12);
		const auto shadowRadius = r * 1.18;
		auto shadowGrad = QRadialGradient(c + shadowOffset, shadowRadius);
		const auto shadowAlpha = int(std::lround(24. + 42. * depth + 16. * hover));
		shadowGrad.setColorAt(0.0, QColor(6, 5, 14, shadowAlpha));
		shadowGrad.setColorAt(0.68, QColor(10, 8, 20, shadowAlpha / 2));
		shadowGrad.setColorAt(1.0, QColor(0, 0, 0, 0));
		p.setPen(Qt::NoPen);
		p.setBrush(shadowGrad);
		p.drawEllipse(c + shadowOffset, shadowRadius, shadowRadius * 0.94);
	}

	// 2. Translucent glass bubble tinted directly by the gift's backdrop colors.
	p.save();
	p.setClipPath(blob);

	{
		const auto coreCenter = QPointF(c.x() - r * 0.14, c.y() - r * 0.16);
		auto bodyGrad = QRadialGradient(coreCenter, r * 1.14);
		bodyGrad.setColorAt(
			0.0,
			MixWithWhite(coreBase, 0.16, 132));
		bodyGrad.setColorAt(
			0.60,
			MixColors(coreBase, edgeBase, 0.55, 162));
		bodyGrad.setColorAt(
			0.88,
			MixWithWhite(edgeBase, 0.22, 194));
		bodyGrad.setColorAt(
			1.0,
			MixWithWhite(coreBase, 0.52, 220));
		p.setPen(Qt::NoPen);
		p.setBrush(bodyGrad);
		p.drawPath(blob);
	}

	// Gift-harmonized iridescent rim sweep around the glass contour.
	{
		const auto angleDeg = std::fmod(
			orb.wobblePhase * 20.0 + orb.index * 57.0,
			360.0);
		auto irid = QConicalGradient(c, angleDeg);
		const auto filmAlpha = int(std::lround(145. + 45. * depth + 35. * hover));
		if (hasGiftBg) {
			const auto c0 = MixWithWhite(coreBase, 0.52, filmAlpha);
			const auto c1 = ShiftHueSoft(coreBase, 24, 0.34, filmAlpha);
			const auto c2 = MixWithWhite(edgeBase, 0.28, filmAlpha);
			const auto c3 = ShiftHueSoft(coreBase, -26, 0.38, filmAlpha);
			irid.setColorAt(0.00, c0);
			irid.setColorAt(0.25, c1);
			irid.setColorAt(0.50, c2);
			irid.setColorAt(0.75, c3);
			irid.setColorAt(1.00, c0);
		} else {
			irid.setColorAt(0.00, QColor(255, 214, 130, filmAlpha));
			irid.setColorAt(0.25, QColor(255, 136, 192, filmAlpha));
			irid.setColorAt(0.50, QColor(146, 124, 255, filmAlpha));
			irid.setColorAt(0.75, QColor(126, 206, 255, filmAlpha));
			irid.setColorAt(1.00, QColor(255, 214, 130, filmAlpha));
		}

		auto innerRimPen = QPen(QBrush(irid), std::max(2.6, r * 0.20));
		innerRimPen.setJoinStyle(Qt::RoundJoin);
		p.setPen(innerRimPen);
		p.setBrush(Qt::NoBrush);
		p.drawPath(blob);
	}

	// Crisp top-left liquid glass specular highlight.
	{
		const auto specCenter = QPointF(c.x() - r * 0.28, c.y() - r * 0.34);
		auto specGrad = QRadialGradient(specCenter, r * 0.60);
		specGrad.setColorAt(0.0, QColor(255, 253, 248, 170));
		specGrad.setColorAt(0.45, MixWithWhite(coreBase, 0.75, 68));
		specGrad.setColorAt(1.0, QColor(255, 255, 255, 0));
		p.setPen(Qt::NoPen);
		p.setBrush(specGrad);
		p.drawEllipse(specCenter, r * 0.54, r * 0.40);
	}

	// Subtle bottom-right internal bounce glow in the gift's lighter tone.
	{
		const auto bounceCenter = QPointF(c.x() + r * 0.28, c.y() + r * 0.34);
		auto bounceGrad = QRadialGradient(bounceCenter, r * 0.56);
		bounceGrad.setColorAt(0.0, MixWithWhite(coreBase, 0.55, 110));
		bounceGrad.setColorAt(0.55, MixWithWhite(edgeBase, 0.35, 42));
		bounceGrad.setColorAt(1.0, QColor(255, 255, 255, 0));
		p.setPen(Qt::NoPen);
		p.setBrush(bounceGrad);
		p.drawEllipse(bounceCenter, r * 0.50, r * 0.40);
	}

	// Delicate stardust glints inside the bubble.
	{
		p.setPen(Qt::NoPen);
		for (auto s = 0; s < 3; ++s) {
			const auto sa = orb.wobblePhase * 0.35 + orb.index * 1.9 + s * 2.09;
			const auto sr = r * (0.50 + 0.22 * ((s % 2 == 0) ? 1.0 : 0.65));
			const auto sx = c.x() + sr * std::cos(sa);
			const auto sy = c.y() + sr * std::sin(sa);
			const auto twinkle = 0.45 + 0.55 * std::sin(orb.wobblePhase * 2.1 + s * 2.3);
			const auto dotR = std::max(0.8, r * 0.034 * (0.8 + 0.4 * twinkle));
			p.setBrush(MixWithWhite(coreBase, 0.85, int(std::lround(155. * twinkle))));
			p.drawEllipse(QPointF(sx, sy), dotR, dotR);
		}
	}

	// 3. Sharp gift sticker centered inside the bubble.
	if (!stickerFrame.isNull()) {
		const auto stickerSide = r * 1.24;
		const auto stickerRect = QRectF(
			c.x() - stickerSide * 0.5,
			c.y() - stickerSide * 0.5,
			stickerSide,
			stickerSide);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);
		p.drawImage(stickerRect, stickerFrame);
	}

	// Light glass glaze over the sticker so it sits inside the bubble.
	{
		const auto glazeCenter = QPointF(c.x() - r * 0.24, c.y() - r * 0.34);
		auto glaze = QRadialGradient(glazeCenter, r * 0.66);
		glaze.setColorAt(0.0, QColor(255, 255, 255, 48 + int(22. * hover)));
		glaze.setColorAt(0.5, QColor(255, 255, 255, 12));
		glaze.setColorAt(1.0, QColor(255, 255, 255, 0));
		p.setPen(Qt::NoPen);
		p.setBrush(glaze);
		p.drawEllipse(glazeCenter, r * 0.58, r * 0.38);
	}

	p.restore(); // End clipPath.

	// 4. Crisp outer pearlescent glass outline tinted by gift backdrop.
	{
		const auto rimAngle = std::fmod(
			orb.wobblePhase * 20.0 + orb.index * 57.0 + 40.0,
			360.0);
		auto rimGrad = QConicalGradient(c, rimAngle);
		const auto rimAlpha = int(std::lround(175. + 55. * depth + 25. * hover));
		const auto r0 = MixWithWhite(coreBase, 0.68, rimAlpha);
		const auto r1 = ShiftHueSoft(coreBase, 22, 0.52, rimAlpha);
		const auto r2 = MixWithWhite(edgeBase, 0.45, rimAlpha);
		const auto r3 = ShiftHueSoft(coreBase, -22, 0.56, rimAlpha);
		rimGrad.setColorAt(0.00, r0);
		rimGrad.setColorAt(0.28, r1);
		rimGrad.setColorAt(0.55, r2);
		rimGrad.setColorAt(0.80, r3);
		rimGrad.setColorAt(1.00, r0);
		auto pen = QPen(QBrush(rimGrad), 1.15 + 0.55 * hover);
		pen.setJoinStyle(Qt::RoundJoin);
		p.setPen(pen);
		p.setBrush(Qt::NoBrush);
		p.drawPath(blob);
	}

	p.restore();
}

QRect ComputeGiftTooltipRect3D(
		const GiftOrbLayout &orb,
		const QString &label,
		const QRect &bounds,
		int maxBottomY) {
	if (label.isEmpty() || bounds.isEmpty()) {
		return QRect();
	}
	const auto font = TooltipFont();
	const auto fm = QFontMetricsF(font);
	const auto textW = fm.horizontalAdvance(label);
	const auto padX = float64(style::ConvertScale(8));
	const auto padY = float64(style::ConvertScale(3));
	const auto pillW = std::ceil(textW + padX * 2.);
	const auto pillH = std::ceil(fm.height() + padY * 2.);

	const auto margin = float64(style::ConvertScale(8));
	const auto gap = float64(style::ConvertScale(5));
	auto x = orb.center.x() - pillW * 0.5;
	x = std::clamp(
		x,
		bounds.left() + margin,
		std::max(bounds.left() + margin, bounds.right() - margin - pillW));

	// Prefer placing above the bubble so it never covers the profile name/status.
	auto y = orb.center.y() - orb.bubbleRadius - pillH - gap;
	const auto bottomLimit = float64(std::min(
		bounds.bottom() - int(margin),
		maxBottomY > 0 ? maxBottomY : bounds.bottom() - int(margin)));
	if (y < bounds.top() + margin) {
		y = orb.center.y() + orb.bubbleRadius + gap;
	}
	y = std::clamp(
		y,
		bounds.top() + margin,
		std::max(bounds.top() + margin, bottomLimit - pillH));

	return QRect(
		int(std::lround(x)),
		int(std::lround(y)),
		int(pillW),
		int(pillH));
}

void PaintGiftTooltip3D(
		QPainter &p,
		const QRect &pillRect,
		const QString &label,
		float64 opacity) {
	const auto alpha = std::clamp(opacity, 0., 1.);
	if (alpha <= 0.04 || label.isEmpty() || pillRect.isEmpty()) {
		return;
	}

	p.save();
	auto hq = PainterHighQualityEnabler(p);
	p.setOpacity(alpha);

	const auto rect = QRectF(pillRect).adjusted(0.5, 0.5, -0.5, -0.5);
	const auto radius = rect.height() * 0.5;

	p.setPen(QPen(QColor(255, 255, 255, 58), 1.0));
	p.setBrush(QColor(16, 17, 22, 232));
	p.drawRoundedRect(rect, radius, radius);

	p.setFont(TooltipFont());
	p.setPen(QColor(248, 249, 252, 248));
	p.drawText(rect, Qt::AlignCenter, label);

	p.restore();
}

} // namespace HoursGram::Customization
