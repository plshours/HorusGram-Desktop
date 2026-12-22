/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"

#include <QtCore/QPointF>
#include <QtCore/QRect>
#include <QtCore/QString>
#include <QtGui/QColor>
#include <QtGui/QImage>

class QPainter;

namespace HoursGram::Customization {

struct GiftOrbLayout {
	QPointF center;
	float64 z = 0.; // [-1, +1]: < 0 behind avatar, >= 0 in front of avatar.
	float64 scale = 1.;
	float64 opacity = 1.;
	float64 bubbleRadius = 20.;
	float64 wobblePhase = 0.;
	int index = 0;
};

[[nodiscard]] GiftOrbLayout ComputeGiftOrbLayout(
	int index,
	int count,
	float64 orbitAngle,
	float64 pitch,
	float64 wobbleTime,
	float64 progress,
	const QRect &userpicRect,
	int topBarWidth,
	float64 hoverAmount,
	const QPointF &dragOffset = QPointF(),
	float64 grabStrength = 0.);

void PaintGiftBubble3D(
	QPainter &p,
	const GiftOrbLayout &orb,
	const QImage &stickerFrame,
	const QColor &tintCenter,
	const QColor &tintEdge,
	float64 hoverAmount);

[[nodiscard]] QRect ComputeGiftTooltipRect3D(
	const GiftOrbLayout &orb,
	const QString &label,
	const QRect &bounds,
	int maxBottomY);

void PaintGiftTooltip3D(
	QPainter &p,
	const QRect &pillRect,
	const QString &label,
	float64 opacity);

} // namespace HoursGram::Customization
