/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "hoursgram/rust/horus_rust_bridge.h"

#include <QtCore/QByteArray>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QLibrary>
#include <QtCore/QStringList>

#include <algorithm>
#include <cstdint>
#include <mutex>

namespace HoursGram::Rust {
namespace {

using AbiVersionFn = uint32_t(*)();
using BlurInPlaceFn = int(*)(uint8_t*, int, int, int, int);
using PrepareGlassBackdropFn = int(*)(uint8_t*, int, int, int, float, int);
using RenderGlassPanelFn = int(*)(uint8_t*, int, int, int, float, uint32_t, float, float);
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
using EaseFn = double(*)(int, double);
using SpringStepFn = SpringStateC(*)(double, double, double, double, double, double);
using StepGiftPhysicsFn = GiftPhysicsStateC(*)(
	GiftPhysicsStateC, int, int, double,
	double, double, double, double, double, double);
using CheckDuplicateSendFn = int(*)(uint64_t, const uint8_t*, int, int64_t);
using SanitizeOutgoingUtf8Fn = int(*)(const uint8_t*, int, uint8_t*, int);
using Utf16LenFn = int(*)(const uint8_t*, int);
using WebviewSessionOpenFn = uint64_t(*)(int64_t);
using WebviewSessionCloseFn = void(*)(uint64_t);
using WebviewCheckNavFn = int(*)(uint64_t, const uint8_t*, int, int);
using WebviewValidateIpcFn = int(*)(uint64_t, const uint8_t*, int, int64_t);
using WebviewGetJsFn = int(*)(uint8_t*, int);

struct EngineApi {
	QLibrary lib;
	AbiVersionFn abiVersion = nullptr;
	BlurInPlaceFn blurInPlace = nullptr;
	PrepareGlassBackdropFn prepareGlassBackdrop = nullptr;
	RenderGlassPanelFn renderGlassPanel = nullptr;
	ExtractCoverTintFn extractCoverTint = nullptr;
	ComputeGiftOrbFn computeGiftOrb = nullptr;
	RenderGiftBubbleFn renderGiftBubble = nullptr;
	EaseFn ease = nullptr;
	SpringStepFn springStep = nullptr;
	StepGiftPhysicsFn stepGiftPhysics = nullptr;
	CheckDuplicateSendFn checkDuplicateSend = nullptr;
	SanitizeOutgoingUtf8Fn sanitizeOutgoingUtf8 = nullptr;
	Utf16LenFn utf16Len = nullptr;
	WebviewSessionOpenFn webviewSessionOpen = nullptr;
	WebviewSessionCloseFn webviewSessionClose = nullptr;
	WebviewCheckNavFn webviewCheckNav = nullptr;
	WebviewValidateIpcFn webviewValidateIpc = nullptr;
	WebviewGetJsFn webviewMemoryCleanupJs = nullptr;
	WebviewGetJsFn webviewGraphiteCssJs = nullptr;
	bool ready = false;
};

[[nodiscard]] EngineApi &Api() {
	// Intentionally heap-allocated so horusgram_rs is never unloaded at
	// process exit while background worker threads (e.g. video blur) may
	// still be executing inside it.
	static EngineApi *const api = new EngineApi();
	static std::once_flag once;
	std::call_once(once, [] {
		QStringList candidates;
		if (const auto app = QCoreApplication::instance()) {
			Q_UNUSED(app);
			const auto appDir = QCoreApplication::applicationDirPath();
#if defined(Q_OS_WIN)
			// Only load from the executable's own directory to prevent DLL hijacking
			// from %CD% (e.g. Downloads) or untrusted %PATH% entries.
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

		for (const auto &path : candidates) {
			const auto info = QFileInfo(path);
			if (!info.exists() || !info.isFile() || info.isSymLink()) {
				continue;
			}
			const auto canonical = info.canonicalFilePath();
			if (canonical.isEmpty()) {
				continue;
			}
			api->lib.setFileName(canonical);
			if (!api->lib.load()) {
				continue;
			}
			api->abiVersion = reinterpret_cast<AbiVersionFn>(
				api->lib.resolve("horus_rs_abi_version"));
			api->blurInPlace = reinterpret_cast<BlurInPlaceFn>(
				api->lib.resolve("horus_blur_bgra_inplace"));
			api->prepareGlassBackdrop = reinterpret_cast<PrepareGlassBackdropFn>(
				api->lib.resolve("horus_prepare_glass_backdrop"));
			api->renderGlassPanel = reinterpret_cast<RenderGlassPanelFn>(
				api->lib.resolve("horus_render_glass_panel"));
			api->extractCoverTint = reinterpret_cast<ExtractCoverTintFn>(
				api->lib.resolve("horus_extract_cover_tint"));
			api->computeGiftOrb = reinterpret_cast<ComputeGiftOrbFn>(
				api->lib.resolve("horus_compute_gift_orb"));
			api->renderGiftBubble = reinterpret_cast<RenderGiftBubbleFn>(
				api->lib.resolve("horus_render_gift_bubble"));
			api->ease = reinterpret_cast<EaseFn>(
				api->lib.resolve("horus_ease"));
			api->springStep = reinterpret_cast<SpringStepFn>(
				api->lib.resolve("horus_spring_step"));
			api->stepGiftPhysics = reinterpret_cast<StepGiftPhysicsFn>(
				api->lib.resolve("horus_step_gift_physics"));
			api->checkDuplicateSend = reinterpret_cast<CheckDuplicateSendFn>(
				api->lib.resolve("horus_check_duplicate_send"));
			api->sanitizeOutgoingUtf8 = reinterpret_cast<SanitizeOutgoingUtf8Fn>(
				api->lib.resolve("horus_sanitize_outgoing_utf8"));
			api->utf16Len = reinterpret_cast<Utf16LenFn>(
				api->lib.resolve("horus_utf16_len"));
			api->webviewSessionOpen = reinterpret_cast<WebviewSessionOpenFn>(
				api->lib.resolve("horus_webview_session_open"));
			api->webviewSessionClose = reinterpret_cast<WebviewSessionCloseFn>(
				api->lib.resolve("horus_webview_session_close"));
			api->webviewCheckNav = reinterpret_cast<WebviewCheckNavFn>(
				api->lib.resolve("horus_webview_check_navigation"));
			api->webviewValidateIpc = reinterpret_cast<WebviewValidateIpcFn>(
				api->lib.resolve("horus_webview_validate_ipc"));
			api->webviewMemoryCleanupJs = reinterpret_cast<WebviewGetJsFn>(
				api->lib.resolve("horus_webview_memory_cleanup_js"));
			api->webviewGraphiteCssJs = reinterpret_cast<WebviewGetJsFn>(
				api->lib.resolve("horus_webview_graphite_css_js"));
			if (api->abiVersion
				&& api->abiVersion() == 3
				&& api->blurInPlace
				&& api->prepareGlassBackdrop
				&& api->renderGlassPanel
				&& api->extractCoverTint
				&& api->computeGiftOrb
				&& api->renderGiftBubble
				&& api->ease
				&& api->springStep
				&& api->stepGiftPhysics
				&& api->checkDuplicateSend
				&& api->sanitizeOutgoingUtf8
				&& api->utf16Len
				&& api->webviewSessionOpen
				&& api->webviewSessionClose
				&& api->webviewCheckNav
				&& api->webviewValidateIpc
				&& api->webviewMemoryCleanupJs
				&& api->webviewGraphiteCssJs) {
				api->ready = true;
				return;
			}
			api->lib.unload();
		}
	});
	return *api;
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

bool PrepareGlassBackdrop(
		QImage &image,
		float saturation,
		int blurRadius) {
	const auto &api = Api();
	if (!api.ready || image.isNull()) {
		return false;
	}
	if (image.format() != QImage::Format_ARGB32_Premultiplied) {
		image = std::move(image).convertToFormat(
			QImage::Format_ARGB32_Premultiplied);
	}
	if (image.isNull()) {
		return false;
	}
	return api.prepareGlassBackdrop(
		image.bits(),
		image.width(),
		image.height(),
		int(image.bytesPerLine()),
		saturation,
		blurRadius) != 0;
}

bool RenderGlassPanel(
		QImage &targetArgb32Premul,
		float radiusPx,
		const QColor &tint,
		float strength,
		float borderPx) {
	const auto &api = Api();
	if (!api.ready
		|| targetArgb32Premul.isNull()
		|| targetArgb32Premul.format() != QImage::Format_ARGB32_Premultiplied) {
		return false;
	}
	const auto tintArgb = tint.isValid() ? uint32_t(tint.rgba()) : 0u;
	return api.renderGlassPanel(
		targetArgb32Premul.bits(),
		targetArgb32Premul.width(),
		targetArgb32Premul.height(),
		int(targetArgb32Premul.bytesPerLine()),
		radiusPx,
		tintArgb,
		strength,
		borderPx) != 0;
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

double Ease(int curveId, double t) {
	const auto &api = Api();
	if (api.ready) {
		return api.ease(curveId, t);
	}
	const auto x = std::clamp(t, 0.0, 1.0);
	const auto inv = 1.0 - x;
	return 1.0 - inv * inv * inv;
}

bool SpringStep(
		double pos,
		double vel,
		double target,
		double stiffness,
		double damping,
		double dt,
		SpringStateC &out) {
	const auto &api = Api();
	if (!api.ready) {
		return false;
	}
	out = api.springStep(pos, vel, target, stiffness, damping, dt);
	return true;
}

bool StepGiftPhysics(
		GiftPhysicsStateC &state,
		bool isHeld,
		bool isHovered,
		double dt,
		double baseCx,
		double baseCy,
		double minX,
		double maxX,
		double minY,
		double maxY) {
	const auto &api = Api();
	if (!api.ready) {
		return false;
	}
	state = api.stepGiftPhysics(
		state,
		isHeld ? 1 : 0,
		isHovered ? 1 : 0,
		dt,
		baseCx,
		baseCy,
		minX,
		maxX,
		minY,
		maxY);
	return true;
}

bool CheckDuplicateSend(
		uint64_t peerId,
		const QString &text,
		int64_t nowMs) {
	const auto &api = Api();
	if (!api.ready || text.isEmpty() || peerId == 0) {
		return false;
	}
	const auto utf8 = text.toUtf8();
	return api.checkDuplicateSend(
		peerId,
		reinterpret_cast<const uint8_t*>(utf8.constData()),
		int(utf8.size()),
		nowMs) != 0;
}

bool SanitizeOutgoingText(QString &text) {
	const auto &api = Api();
	if (!api.ready || text.isEmpty()) {
		return false;
	}
	const auto utf8 = text.toUtf8();
	QByteArray out(utf8.size(), Qt::Uninitialized);
	const auto written = api.sanitizeOutgoingUtf8(
		reinterpret_cast<const uint8_t*>(utf8.constData()),
		int(utf8.size()),
		reinterpret_cast<uint8_t*>(out.data()),
		int(out.size()));
	if (written < 0) {
		return false;
	}
	text = QString::fromUtf8(out.constData(), written);
	return true;
}

int Utf16Len(const QString &text) {
	const auto &api = Api();
	if (!api.ready) {
		return int(text.size());
	}
	const auto utf8 = text.toUtf8();
	return api.utf16Len(
		reinterpret_cast<const uint8_t*>(utf8.constData()),
		int(utf8.size()));
}

uint64_t WebviewSessionOpen(int64_t nowMs) {
	const auto &api = Api();
	return api.ready ? api.webviewSessionOpen(nowMs) : 0;
}

void WebviewSessionClose(uint64_t sessionId) {
	const auto &api = Api();
	if (api.ready && sessionId != 0) {
		api.webviewSessionClose(sessionId);
	}
}

bool WebviewCheckNavigation(
		uint64_t sessionId,
		const QString &url,
		bool isExternalLink) {
	const auto &api = Api();
	if (!api.ready) {
		return true;
	}
	const auto utf8 = url.toUtf8();
	return api.webviewCheckNav(
		sessionId,
		reinterpret_cast<const uint8_t*>(utf8.constData()),
		int(utf8.size()),
		isExternalLink ? 1 : 0) != 0;
}

int WebviewValidateIpc(
		uint64_t sessionId,
		const QByteArray &payload,
		int64_t nowMs) {
	const auto &api = Api();
	if (!api.ready) {
		return 0;
	}
	return api.webviewValidateIpc(
		sessionId,
		reinterpret_cast<const uint8_t*>(payload.constData()),
		int(payload.size()),
		nowMs);
}

QByteArray WebviewMemoryCleanupJs() {
	const auto &api = Api();
	if (!api.ready) {
		return {};
	}
	const auto needed = api.webviewMemoryCleanupJs(nullptr, 0);
	if (needed <= 0) {
		return {};
	}
	QByteArray out(needed, Qt::Uninitialized);
	const auto written = api.webviewMemoryCleanupJs(
		reinterpret_cast<uint8_t*>(out.data()),
		needed);
	out.resize(std::max(0, written));
	return out;
}

QByteArray WebviewGraphiteCssJs() {
	const auto &api = Api();
	if (!api.ready) {
		return {};
	}
	const auto needed = api.webviewGraphiteCssJs(nullptr, 0);
	if (needed <= 0) {
		return {};
	}
	QByteArray out(needed, Qt::Uninitialized);
	const auto written = api.webviewGraphiteCssJs(
		reinterpret_cast<uint8_t*>(out.data()),
		needed);
	out.resize(std::max(0, written));
	return out;
}

} // namespace HoursGram::Rust
