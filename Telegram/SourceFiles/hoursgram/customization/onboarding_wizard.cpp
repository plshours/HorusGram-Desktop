// This is the source code of HorusGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
#include "hoursgram/customization/onboarding_wizard.h"

#include "ayu/ayu_settings.h"
#include "hoursgram/customization/profile_style.h"
#include "hoursgram/music/music_common.h"
#include "main/main_session.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"
#include "ui/painter.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#include <QtGui/QLinearGradient>
#include <QtGui/QRadialGradient>

namespace HoursGram::Customization {
namespace {

using HoursGram::Music::Tr;

constexpr auto kTotalSteps = 4;
constexpr auto kCardMaxWidth = 460;
constexpr auto kCardRadius = 24;

[[nodiscard]] rpl::event_stream<Window::SessionController*> &RequestsStream() {
	static auto result = rpl::event_stream<Window::SessionController*>();
	return result;
}

class CardSurface final : public Ui::RpWidget {
public:
	explicit CardSurface(QWidget *parent) : Ui::RpWidget(parent) {
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		const auto r = rect().adjusted(1, 1, -1, -1);
		p.setPen(QPen(QColor(255, 255, 255, 26), 1.0));
		p.setBrush(QColor(20, 21, 26, 245));
		p.drawRoundedRect(r, kCardRadius, kCardRadius);

		// Subtle Desktop Graphite top-edge glass sheen.
		auto topGrad = QLinearGradient(r.left() + kCardRadius, r.top(), r.right() - kCardRadius, r.top());
		topGrad.setColorAt(0.0, QColor(255, 255, 255, 0));
		topGrad.setColorAt(0.25, QColor(255, 255, 255, 58));
		topGrad.setColorAt(0.75, QColor(255, 255, 255, 58));
		topGrad.setColorAt(1.0, QColor(255, 255, 255, 0));
		p.setPen(QPen(QBrush(topGrad), 1.0));
		p.drawLine(r.left() + kCardRadius, r.top(), r.right() - kCardRadius, r.top());
	}
};

class LogoBadge final : public Ui::RpWidget {
public:
	LogoBadge(QWidget *parent, QImage logo)
	: RpWidget(parent)
	, _logo(std::move(logo)) {
		resize(72, 72);
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		const auto r = rect().adjusted(2, 2, -2, -2);
		p.setPen(QPen(QColor(91, 140, 245, 95), 1.2));
		p.setBrush(QColor(14, 15, 19));
		p.drawRoundedRect(r, 18, 18);
		if (!_logo.isNull()) {
			const auto inner = r.adjusted(10, 10, -10, -10);
			p.drawImage(inner, _logo);
		}
	}

private:
	QImage _logo;
};

class StepDots final : public Ui::RpWidget {
public:
	StepDots(QWidget *parent, int active)
	: RpWidget(parent)
	, _active(active) {
		resize(120, 14);
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		p.setPen(Qt::NoPen);
		const auto totalW = (kTotalSteps - 1) * 14 + 28;
		auto x = (width() - totalW) / 2;
		const auto y = (height() - 6) / 2;
		for (auto i = 0; i < kTotalSteps; ++i) {
			const auto active = (i == _active);
			const auto w = active ? 22 : 6;
			p.setBrush(active
				? QColor(91, 140, 245)
				: (i < _active ? QColor(142, 178, 250, 150) : QColor(255, 255, 255, 42)));
			p.drawRoundedRect(x, y, w, 6, 3, 3);
			x += w + 8;
		}
	}

private:
	int _active = 0;
};

void AddToggle(
		not_null<Ui::VerticalLayout*> layout,
		const QString &label,
		bool initial,
		Fn<void(bool)> onChanged) {
	const auto cb = layout->add(
		object_ptr<Ui::Checkbox>(
			layout,
			label,
			initial,
			st::defaultBoxCheckbox),
		QMargins(24, 6, 24, 6));
	cb->checkedChanges(
	) | rpl::on_next([cb_fn = std::move(onChanged)](bool checked) {
		cb_fn(checked);
	}, cb->lifetime());
}

} // namespace

OnboardingOverlay::OnboardingOverlay(
	not_null<QWidget*> parent,
	not_null<Window::SessionController*> controller,
	Fn<void()> onFinished)
: RpWidget(parent)
, _controller(controller)
, _onFinished(std::move(onFinished)) {
	_logo = QImage(u":/gui/art/logo_256.png"_q);
	buildStep(0, 1);
	show();
	raise();
	startEnterAnimation();
}

void OnboardingOverlay::startEnterAnimation() {
	_dismissing = false;
	_appearAnim.start(
		[=] {
			updateCardGeometry();
			update();
		},
		0.0,
		1.0,
		340,
		anim::easeOutCubic);
}

void OnboardingOverlay::dismissAnimated() {
	if (_dismissing) {
		return;
	}
	_dismissing = true;
	AyuSettings::getInstance().setOnboardingDone(true);
	_appearAnim.start(
		[=] {
			updateCardGeometry();
			update();
			if (!_appearAnim.animating()) {
				if (const auto done = std::move(_onFinished)) {
					done();
				}
			}
		},
		_appearAnim.value(1.0),
		0.0,
		260,
		anim::easeOutCubic);
}

void OnboardingOverlay::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	const auto alpha = _appearAnim.value(_dismissing ? 0.0 : 1.0);
	p.setOpacity(std::clamp(alpha, 0.0, 1.0));
	p.fillRect(rect(), QColor(10, 10, 13, 246));

	// Subtle Graphite obsidian ambient glow behind the setup card.
	auto glow = QRadialGradient(width() * 0.5, height() * 0.28, std::max(width(), height()) * 0.55);
	glow.setColorAt(0.0, QColor(91, 140, 245, 36));
	glow.setColorAt(0.55, QColor(91, 140, 245, 10));
	glow.setColorAt(1.0, QColor(10, 10, 13, 0));
	p.fillRect(rect(), glow);
}

void OnboardingOverlay::resizeEvent(QResizeEvent *e) {
	updateCardGeometry();
}

void OnboardingOverlay::updateCardGeometry() {
	if (!_card) {
		return;
	}
	const auto appear = _appearAnim.value(_dismissing ? 0.0 : 1.0);
	const auto stepProgress = _stepAnim.value(1.0);
	const auto maxW = std::min(kCardMaxWidth, std::max(280, width() - 40));
	_card->resizeToWidth(maxW);
	const auto cardH = _card->height();
	const auto slideX = int(std::round((1.0 - stepProgress) * 36.0 * _slideDirection));
	const auto slideY = int(std::round((1.0 - appear) * 24.0));
	const auto x = (width() - maxW) / 2 + slideX;
	const auto y = std::max(20, (height() - cardH) / 2) + slideY;
	_card->move(x, y);
}

void OnboardingOverlay::buildStep(int step, int direction) {
	_step = std::clamp(step, 0, kTotalSteps - 1);
	_slideDirection = direction;
	_card.destroy();

	auto surface = object_ptr<CardSurface>(this);
	const auto layout = Ui::CreateChild<Ui::VerticalLayout>(surface.data());
	auto &settings = AyuSettings::getInstance();

	// Top progress dots.
	layout->add(
		object_ptr<StepDots>(layout, _step),
		QMargins(0, 22, 0, 12),
		style::al_top);

	if (_step == 0) {
		// Step 0: Welcome ("Настройте ваш аккаунт? Вы готовы? Да / Пропустить")
		layout->add(
			object_ptr<LogoBadge>(layout, _logo),
			QMargins(0, 4, 0, 14),
			style::al_top);

		const auto title = layout->add(
			object_ptr<Ui::FlatLabel>(
				layout,
				Tr("Set up your account", "Настройте ваш аккаунт"),
				st::boxTitle),
			QMargins(24, 0, 24, 8),
			style::al_top);
		title->setTryMakeSimilarLines(true);

		const auto sub = layout->add(
			object_ptr<Ui::FlatLabel>(
				layout,
				Tr(
					"Are you ready to personalize HorusGram? Choose your theme, sidebar tabs, Ghost mode, and anti-delete in 3 quick steps.",
					"Вы готовы настроить HorusGram под себя? Выберите оформление, вкладки панели, режим призрака и сохранение удалённых сообщений за 3 шага."),
				st::boxLabel),
			QMargins(28, 0, 28, 22),
			style::al_top);
		sub->setTryMakeSimilarLines(true);

		const auto startBtn = layout->add(
			object_ptr<Ui::RoundButton>(
				layout,
				rpl::single(Tr("Yes, let's set up", "Да, настроить")),
				st::defaultActiveButton),
			QMargins(24, 0, 24, 10));
		startBtn->setTextTransform(Ui::RoundButton::TextTransform::NoTransform);
		startBtn->setClickedCallback([=] {
			buildStep(1, 1);
		});

		const auto skipBtn = layout->add(
			object_ptr<Ui::RoundButton>(
				layout,
				rpl::single(Tr("Skip to chats", "Пропустить")),
				st::defaultLightButton),
			QMargins(24, 0, 24, 24));
		skipBtn->setTextTransform(Ui::RoundButton::TextTransform::NoTransform);
		skipBtn->setClickedCallback([=] {
			dismissAnimated();
		});
	} else if (_step == 1) {
		// Step 1: Appearance & Profile
		layout->add(
			object_ptr<Ui::FlatLabel>(
				layout,
				Tr("Appearance & Profile", "Оформление и профиль"),
				st::boxTitle),
			QMargins(24, 4, 24, 4),
			style::al_top);
		layout->add(
			object_ptr<Ui::FlatLabel>(
				layout,
				Tr("Pick the look of HorusGram and your profile card.", "Выберите стиль клиента и оформление профиля."),
				st::boxLabel),
			QMargins(24, 0, 24, 12),
			style::al_top);

		AddToggle(
			layout,
			Tr("HorusGram Graphite theme", "Графитовый дизайн HorusGram Graphite"),
			settings.clientTheme() == 4,
			[](bool on) {
				AyuSettings::getInstance().setClientTheme(on ? 4 : 0);
			});
		AddToggle(
			layout,
			Tr("Material switches", "Переключатели в стиле Material"),
			settings.materialSwitches(),
			[](bool on) {
				AyuSettings::getInstance().setMaterialSwitches(on);
			});
		AddToggle(
			layout,
			Tr("Hide Premium statuses", "Скрыть премиум-статусы"),
			settings.hidePremiumStatuses(),
			[](bool on) {
				AyuSettings::getInstance().setHidePremiumStatuses(on);
			});

		const auto profBtn = layout->add(
			object_ptr<Ui::RoundButton>(
				layout,
				rpl::single(Tr("Customize profile frame & banner", "Настроить рамку и баннер профиля")),
				st::defaultLightButton),
			QMargins(24, 10, 24, 14));
		profBtn->setTextTransform(Ui::RoundButton::TextTransform::NoTransform);
		profBtn->setClickedCallback([=] {
			ShowProfileStyleBox(_controller);
		});

		const auto nextBtn = layout->add(
			object_ptr<Ui::RoundButton>(
				layout,
				rpl::single(Tr("Next: Sidebar & Tabs", "Далее: Вкладки и панель")),
				st::defaultActiveButton),
			QMargins(24, 0, 24, 8));
		nextBtn->setTextTransform(Ui::RoundButton::TextTransform::NoTransform);
		nextBtn->setClickedCallback([=] {
			buildStep(2, 1);
		});

		const auto backBtn = layout->add(
			object_ptr<Ui::RoundButton>(
				layout,
				rpl::single(Tr("Back", "Назад")),
				st::defaultLightButton),
			QMargins(24, 0, 24, 22));
		backBtn->setTextTransform(Ui::RoundButton::TextTransform::NoTransform);
		backBtn->setClickedCallback([=] {
			buildStep(0, -1);
		});
	} else if (_step == 2) {
		// Step 2: Sidebar & Tabs
		layout->add(
			object_ptr<Ui::FlatLabel>(
				layout,
				Tr("Sidebar & Tabs", "Вкладки и боковая панель"),
				st::boxTitle),
			QMargins(24, 4, 24, 4),
			style::al_top);
		layout->add(
			object_ptr<Ui::FlatLabel>(
				layout,
				Tr("Choose which icons appear in the left bar and how folders behave.", "Выберите, какие значки показывать слева и как выглядят папки."),
				st::boxLabel),
			QMargins(24, 0, 24, 12),
			style::al_top);

		AddToggle(
			layout,
			Tr("Show «Saved» icon", "Показывать значок «Избранное»"),
			settings.showSideBarSaved(),
			[](bool on) {
				AyuSettings::getInstance().setShowSideBarSaved(on);
			});
		AddToggle(
			layout,
			Tr("Show «Music» icon", "Показывать значок «Музыка»"),
			settings.showSideBarMusic(),
			[](bool on) {
				AyuSettings::getInstance().setShowSideBarMusic(on);
			});
		AddToggle(
			layout,
			Tr("Show «HM Code» icon", "Показывать значок «HM Code»"),
			settings.showSideBarCode(),
			[](bool on) {
				AyuSettings::getInstance().setShowSideBarCode(on);
			});
		AddToggle(
			layout,
			Tr("Hide «All Chats» tab", "Скрыть вкладку «Все чаты»"),
			settings.hideAllChatsFolder(),
			[](bool on) {
				AyuSettings::getInstance().setHideAllChatsFolder(on);
			});
		AddToggle(
			layout,
			Tr("Hide folder unread counters", "Скрыть счётчики на папках"),
			settings.hideNotificationCounters(),
			[](bool on) {
				AyuSettings::getInstance().setHideNotificationCounters(on);
			});

		const auto nextBtn = layout->add(
			object_ptr<Ui::RoundButton>(
				layout,
				rpl::single(Tr("Next: Ghost & Privacy", "Далее: Призрак и антиудаление")),
				st::defaultActiveButton),
			QMargins(24, 12, 24, 8));
		nextBtn->setTextTransform(Ui::RoundButton::TextTransform::NoTransform);
		nextBtn->setClickedCallback([=] {
			buildStep(3, 1);
		});

		const auto backBtn = layout->add(
			object_ptr<Ui::RoundButton>(
				layout,
				rpl::single(Tr("Back", "Назад")),
				st::defaultLightButton),
			QMargins(24, 0, 24, 22));
		backBtn->setTextTransform(Ui::RoundButton::TextTransform::NoTransform);
		backBtn->setClickedCallback([=] {
			buildStep(1, -1);
		});
	} else {
		// Step 3: Ghost Mode & Anti-Delete
		auto &ghost = AyuSettings::ghost(&_controller->session());
		layout->add(
			object_ptr<Ui::FlatLabel>(
				layout,
				Tr("Ghost Mode & Anti-Delete", "Призрак и удалённые сообщения"),
				st::boxTitle),
			QMargins(24, 4, 24, 4),
			style::al_top);
		layout->add(
			object_ptr<Ui::FlatLabel>(
				layout,
				Tr("Control invisibility, deleted messages, and edit history.", "Настройте невидимку, чтение удалённых сообщений и историю правок."),
				st::boxLabel),
			QMargins(24, 0, 24, 12),
			style::al_top);

		const auto session = &_controller->session();
		AddToggle(
			layout,
			Tr("Enable Ghost Mode (hide read, typing, online)", "Включить режим Призрака (не читать, не печатать, скрыть онлайн)"),
			ghost.isGhostModeActive(),
			[session](bool on) {
				AyuSettings::ghost(session).setGhostModeEnabled(on);
			});
		AddToggle(
			layout,
			Tr("Keep deleted messages", "Сохранять и читать удалённые сообщения"),
			settings.saveDeletedMessages(),
			[](bool on) {
				AyuSettings::getInstance().setSaveDeletedMessages(on);
			});
		AddToggle(
			layout,
			Tr("Save message edit history", "Сохранять историю изменений сообщений"),
			settings.saveMessagesHistory(),
			[](bool on) {
				AyuSettings::getInstance().setSaveMessagesHistory(on);
			});
		AddToggle(
			layout,
			Tr("Disable Telegram ads", "Отключить рекламу в каналах"),
			settings.disableAds(),
			[](bool on) {
				AyuSettings::getInstance().setDisableAds(on);
			});

		const auto doneBtn = layout->add(
			object_ptr<Ui::RoundButton>(
				layout,
				rpl::single(Tr("Done — Open Chats", "Готово — перейти к чатам")),
				st::defaultActiveButton),
			QMargins(24, 14, 24, 8));
		doneBtn->setTextTransform(Ui::RoundButton::TextTransform::NoTransform);
		doneBtn->setClickedCallback([=] {
			dismissAnimated();
		});

		const auto backBtn = layout->add(
			object_ptr<Ui::RoundButton>(
				layout,
				rpl::single(Tr("Back", "Назад")),
				st::defaultLightButton),
			QMargins(24, 0, 24, 22));
		backBtn->setTextTransform(Ui::RoundButton::TextTransform::NoTransform);
		backBtn->setClickedCallback([=] {
			buildStep(2, -1);
		});
	}

	const auto rawSurface = surface.data();
	surface->widthValue(
	) | rpl::on_next([=](int w) {
		if (w > 0) {
			layout->resizeToWidth(w);
			rawSurface->resize(w, layout->height());
		}
	}, surface->lifetime());
	layout->heightValue(
	) | rpl::on_next([=](int h) {
		if (rawSurface->width() > 0 && h > 0) {
			rawSurface->resize(rawSurface->width(), h);
			updateCardGeometry();
		}
	}, surface->lifetime());

	_card = std::move(surface);
	_card->show();
	_stepAnim.start(
		[=] { updateCardGeometry(); },
		0.0,
		1.0,
		260,
		anim::easeOutCubic);
	updateCardGeometry();
}

bool ShouldShowOnboarding() {
	return !AyuSettings::getInstance().onboardingDone();
}

void RequestShowOnboarding(not_null<Window::SessionController*> controller) {
	RequestsStream().fire(controller.get());
}

rpl::producer<Window::SessionController*> OnboardingRequests() {
	return RequestsStream().events();
}

} // namespace HoursGram::Customization
