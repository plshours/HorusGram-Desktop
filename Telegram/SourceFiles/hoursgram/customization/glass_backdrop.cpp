/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "hoursgram/customization/glass_backdrop.h"

#include "hoursgram/rust/horus_rust_bridge.h"
#include "ui/image/image_prepare.h"
#include "ui/ui_utility.h"
#include "ui/widgets/buttons.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QEvent>
#include <QtCore/QPointer>
#include <QtGui/QGuiApplication>
#include <QtGui/QPainter>
#include <QtGui/QScreen>
#include <QtWidgets/QWidget>

namespace HoursGram::Customization {
namespace {

// The picture is blurred at a quarter of its size, which is both much
// faster and softer: 7px there are 28px on the screen.
constexpr auto kDownscale = 4;
constexpr auto kBlurRadius = 7;
constexpr auto kSaturation = 1.35;

// The tint of the viewer over the glass, 42% of a near black.
constexpr auto kTintAlpha = 107;

// The tint without glass under it: the viewer is not see-through then,
// or the desktop shows at its sides.
constexpr auto kSolidAlpha = 235;

class BackdropWidget final : public QWidget {
public:
	BackdropWidget(QImage glass, QWidget *viewer)
	: QWidget(
		nullptr,
		Qt::FramelessWindowHint
			| Qt::Tool
			| Qt::WindowDoesNotAcceptFocus
			| Qt::WindowTransparentForInput
			| Qt::NoDropShadowWindowHint)
	, _glass(std::move(glass))
	, _viewer(viewer) {
		setAttribute(Qt::WA_ShowWithoutActivating, true);
		setAttribute(Qt::WA_DeleteOnClose, true);
		setAttribute(Qt::WA_NoSystemBackground, true);
		setAttribute(Qt::WA_TransparentForMouseEvents, true);
		setFocusPolicy(Qt::NoFocus);

		if (const auto v = _viewer.data()) {
			v->installEventFilter(this);
		}
		if (const auto app = qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
			connect(app, &QGuiApplication::applicationStateChanged, this, [=](Qt::ApplicationState state) {
				if (state != Qt::ApplicationActive) {
					HideGlassBackdrop();
				}
			});
		}
	}

	~BackdropWidget() override {
		if (const auto v = _viewer.data()) {
			v->removeEventFilter(this);
		}
	}

	void keepUnder(QWidget *viewer) {
		if (viewer && _viewer != viewer) {
			if (const auto old = _viewer.data()) {
				old->removeEventFilter(this);
			}
			_viewer = viewer;
			viewer->installEventFilter(this);
		}
		if (const auto v = _viewer.data()) {
			if (v->isHidden() || v->isMinimized()) {
				HideGlassBackdrop();
				return;
			}
			stackUnder(v);
		}
	}

protected:
	void paintEvent(QPaintEvent *) override {
		auto p = QPainter(this);
		p.setRenderHint(QPainter::SmoothPixmapTransform);
		p.drawImage(rect(), _glass);
	}

	bool eventFilter(QObject *watched, QEvent *event) override {
		if (watched == _viewer.data()) {
			switch (event->type()) {
			case QEvent::Hide:
			case QEvent::Close:
			case QEvent::Destroy:
			case QEvent::WindowDeactivate:
				HideGlassBackdrop();
				break;
			case QEvent::WindowStateChange:
				if (const auto v = _viewer.data(); !v || v->isMinimized()) {
					HideGlassBackdrop();
				}
				break;
			case QEvent::WindowActivate:
			case QEvent::Show:
			case QEvent::ZOrderChange:
				if (const auto v = _viewer.data(); v && !v->isHidden() && !v->isMinimized()) {
					stackUnder(v);
				}
				break;
			default:
				break;
			}
		}
		return QWidget::eventFilter(watched, event);
	}

private:
	QImage _glass;
	QPointer<QWidget> _viewer;
};

[[nodiscard]] QPointer<BackdropWidget> &Backdrop() {
	static auto result = QPointer<BackdropWidget>();
	return result;
}

// A picture of the screen that came out blank, all white or all black,
// is no glass: some systems do not let the screen be read.
[[nodiscard]] bool LooksBlank(const QImage &image) {
	if (image.isNull()) {
		return true;
	}
	const auto small = image.scaled(
		16,
		16,
		Qt::IgnoreAspectRatio,
		Qt::FastTransformation).convertToFormat(QImage::Format_ARGB32);
	auto low = 255, high = 0;
	for (auto y = 0; y != small.height(); ++y) {
		for (auto x = 0; x != small.width(); ++x) {
			const auto gray = qGray(small.pixel(x, y));
			low = std::min(low, gray);
			high = std::max(high, gray);
		}
	}
	return (high - low) < 6;
}

// Blurring takes the colors out of a picture, so they are made a little
// richer first, the way frosted glass looks.
void Saturate(QImage &image) {
	const auto clamp = [](float64 value) {
		return int(std::clamp(value, 0., 255.));
	};
	for (auto y = 0, height = image.height(); y != height; ++y) {
		const auto line = reinterpret_cast<QRgb*>(image.scanLine(y));
		for (auto x = 0, width = image.width(); x != width; ++x) {
			const auto color = line[x];
			const auto r = qRed(color);
			const auto g = qGreen(color);
			const auto b = qBlue(color);
			const auto gray = (r * 299 + g * 587 + b * 114) / 1000.;
			line[x] = qRgba(
				clamp(gray + (r - gray) * kSaturation),
				clamp(gray + (g - gray) * kSaturation),
				clamp(gray + (b - gray) * kSaturation),
				qAlpha(color));
		}
	}
}

[[nodiscard]] QImage PrepareGlass(QImage image) {
	const auto size = QSize(
		std::max(image.width() / kDownscale, 1),
		std::max(image.height() / kDownscale, 1));
	auto small = image.scaled(
		size,
		Qt::IgnoreAspectRatio,
		Qt::SmoothTransformation
	).convertToFormat(QImage::Format_ARGB32_Premultiplied);
	small.setDevicePixelRatio(1.);
	if (HoursGram::Rust::PrepareGlassBackdrop(
			small,
			float(kSaturation),
			kBlurRadius)) {
		return small;
	}
	Saturate(small);
	return Images::BlurLargeImage(std::move(small), kBlurRadius);
}

} // namespace

void ShowGlassBackdrop(not_null<QWidget*> sourceWindow, QWidget *viewer) {
	const auto hadBackdrop = (Backdrop() != nullptr);
	HideGlassBackdrop();
	if (!Ui::HoursGramGraphite()
		|| sourceWindow->isHidden()
		|| sourceWindow->isMinimized()
		|| sourceWindow->size().isEmpty()) {
		return;
	}
	// If a previous backdrop was just torn down, skip re-grabbing the same
	// compositor frame so we never snapshot the old photo/video or old blur.
	if (hadBackdrop) {
		QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 16);
	}
	const auto screen = sourceWindow->screen();
	if (!screen) {
		return;
	}
	// Capture the screen where the source window lives, using its actual
	// virtual-desktop coordinates on multi-monitor setups.
	const auto geometry = screen->geometry();
	auto image = screen->grabWindow(
		0,
		geometry.x(),
		geometry.y(),
		geometry.width(),
		geometry.height()).toImage();
	if (LooksBlank(image)) {
		return;
	}
	auto glass = PrepareGlass(std::move(image));

	const auto cover = new BackdropWidget(std::move(glass), viewer);
	cover->setGeometry(geometry);
	cover->show();
	if (viewer && !viewer->isHidden()) {
		cover->keepUnder(viewer);
	}
	Backdrop() = cover;
}

void StackGlassBackdropUnder(QWidget *viewer) {
	if (const auto cover = Backdrop().data()) {
		cover->keepUnder(viewer);
	}
}

void HideGlassBackdrop() {
	if (const auto cover = Backdrop().data()) {
		Backdrop() = nullptr;
		cover->hide();
		cover->deleteLater();
	}
}

QColor ViewerBackground(QColor themed) {
	if (!Ui::HoursGramGraphite()) {
		return themed;
	}
	const auto cover = Backdrop().data();
	return QColor(
		10,
		10,
		12,
		(cover && cover->isVisible()) ? kTintAlpha : kSolidAlpha);
}

} // namespace HoursGram::Customization
