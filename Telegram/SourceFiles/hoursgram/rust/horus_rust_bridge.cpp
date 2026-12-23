/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "hoursgram/rust/horus_rust_bridge.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QLibrary>
#include <QtCore/QStringList>

#include <cstdint>
#include <mutex>

namespace HoursGram::Rust {
namespace {

using AbiVersionFn = uint32_t(*)();
using BlurInPlaceFn = int(*)(uint8_t*, int, int, int, int);
using ExtractCoverTintFn = uint32_t(*)(const uint8_t*, int, int, int);
using ComputeGiftOrbFn = GiftOrbLayoutC(*)(
	int, int,
	double, double, double, double,
	double, double, double, double,
	double, double, double, double, double);
using RenderGiftBubbleFn = int(*)(
	uint8_t*, int, int, int,
	float, float, int, float, float,
	uint32_t, uint32_t, int);

struct EngineApi {
	QLibrary lib;
	AbiVersionFn abiVersion = nullptr;
	BlurInPlaceFn blurInPlace = nullptr;
	ExtractCoverTintFn extractCoverTint = nullptr;
	ComputeGiftOrbFn computeGiftOrb = nullptr;
	RenderGiftBubbleFn renderGiftBubble = nullptr;
	bool ready = false;
};

[[nodiscard]] EngineApi &Api() {
	static EngineApi api;
	static std::once_flag once;
	std::call_once(once, [] {
		QStringList candidates;
		if (const auto app = QCoreApplication::instance()) {
			Q_UNUSED(app);
			const auto appDir = QCoreApplication::applicationDirPath();
#if defined(Q_OS_WIN)
			candidates << (appDir + QStringLiteral("/horusgram_rs.dll"));
#elif defined(Q_OS_MAC)
			candidates << (appDir + QStringLiteral("/../Frameworks/libhorusgram_rs.dylib"));
			candidates << (appDir + QStringLiteral("/libhorusgram_rs.dylib"));
#else
			candidates << (appDir + QStringLiteral("/libhorusgram_rs.so"));
			candidates << (appDir + QStringLiteral("/../lib/libhorusgram_rs.so"));
			candidates << QStringLiteral("/usr/lib/libhorusgram_rs.so");
			candidates << QStringLiteral("/usr/local/lib/libhorusgram_rs.so");
#endif
		}
		candidates << QStringLiteral("horusgram_rs");

		for (const auto &path : candidates) {
			api.lib.setFileName(path);
			if (!api.lib.load()) {
				continue;
			}
			api.abiVersion = reinterpret_cast<AbiVersionFn>(
				api.lib.resolve("horus_rs_abi_version"));
			api.blurInPlace = reinterpret_cast<BlurInPlaceFn>(
				api.lib.resolve("horus_blur_bgra_inplace"));
			api.extractCoverTint = reinterpret_cast<ExtractCoverTintFn>(
				api.lib.resolve("horus_extract_cover_tint"));
			api.computeGiftOrb = reinterpret_cast<ComputeGiftOrbFn>(
				api.lib.resolve("horus_compute_gift_orb"));
			api.renderGiftBubble = reinterpret_cast<RenderGiftBubbleFn>(
				api.lib.resolve("horus_render_gift_bubble"));
			if (api.abiVersion
				&& api.abiVersion() == 1
				&& api.blurInPlace
				&& api.extractCoverTint
				&& api.computeGiftOrb
				&& api.renderGiftBubble) {
				api.ready = true;
				return;
			}
			api.lib.unload();
		}
	});
	return api;
}

} // namespace

bool IsLoaded() {
	return Api().ready;
}

bool BlurInPlace(QImage &image, int radius) {
	const auto &api = Api();
	if (!api.ready || image.isNull() || radius <= 0) {
		return false;
	}
	if (image.format() != QImage::Format_ARGB32_Premultiplied) {
		image = std::move(image).convertToFormat(
			QImage::Format_ARGB32_Premultiplied);
	}
	if (image.isNull()) {
		return false;
	}
	return api.blurInPlace(
		image.bits(),
		image.width(),
		image.height(),
		int(image.bytesPerLine()),
		radius) != 0;
}

std::optional<QColor> ExtractCoverTint(const QImage &image) {
	const auto &api = Api();
	if (!api.ready) {
		return std::nullopt;
	}
	if (image.isNull()) {
		return QColor(0, 0, 0, 0);
	}
	const auto argbImage = (image.format() == QImage::Format_ARGB32_Premultiplied
		|| image.format() == QImage::Format_ARGB32)
		? image
		: image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
	const auto packed = api.extractCoverTint(
		argbImage.constBits(),
		argbImage.width(),
		argbImage.height(),
		int(argbImage.bytesPerLine()));
	if (packed == 0) {
		return QColor(0, 0, 0, 0);
	}
	return QColor::fromRgba(packed);
}

bool ComputeGiftOrb(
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
		GiftOrbLayoutC &out) {
	const auto &api = Api();
	if (!api.ready) {
		return false;
	}
	out = api.computeGiftOrb(
		index,
		count,
		orbitAngle,
		pitch,
		wobbleTime,
		progress,
		userpicX,
		userpicY,
		userpicW,
		userpicH,
		topBarWidth,
		hoverAmount,
		dragDx,
		dragDy,
		grabStrength);
	return true;
}

bool RenderGiftBubble(
		QImage &targetArgb32Premul,
		float radiusPx,
		float wobblePhase,
		int seed,
		float depth,
		float hover,
		const QColor &coreColor,
		const QColor &edgeColor,
		bool hasGiftBg) {
	const auto &api = Api();
	if (!api.ready
		|| targetArgb32Premul.isNull()
		|| targetArgb32Premul.format() != QImage::Format_ARGB32_Premultiplied) {
		return false;
	}
	return api.renderGiftBubble(
		targetArgb32Premul.bits(),
		targetArgb32Premul.width(),
		targetArgb32Premul.height(),
		int(targetArgb32Premul.bytesPerLine()),
		radiusPx,
		wobblePhase,
		seed,
		depth,
		hover,
		uint32_t(coreColor.rgba()),
		uint32_t(edgeColor.rgba()),
		hasGiftBg ? 1 : 0) != 0;
}

} // namespace HoursGram::Rust
