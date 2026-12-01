// This is the source code of HorusGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
#include "hoursgram/customization/profile_style.h"

#include "apiwrap.h"
#include "data/data_peer.h"
#include "data/data_user.h"
#include "hoursgram/music/music_common.h"
#include "main/main_session.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/userpic_view.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "styles/style_basic.h"
#include "styles/style_layers.h"
#include "styles/style_widgets.h"

#include <QtGui/QFontDatabase>
#include <QtGui/QConicalGradient>
#include <QtGui/QPainterPath>

namespace HoursGram::Customization {
namespace {

using HoursGram::Music::Tr;

// One mark, then eight bits: the version, the frame and the font.
constexpr auto kMark = char16_t(0x2063);
constexpr auto kZero = char16_t(0x2061);
constexpr auto kOne = char16_t(0x2062);
constexpr auto kBits = 8;
constexpr auto kVersion = 1;
constexpr auto kFrames = 7;
constexpr auto kFonts = 5;

constexpr auto kBioLimit = 70;
constexpr auto kBioLimitPremium = 140;

[[nodiscard]] QString Encode(ProfileStyle style) {
	if (style.empty()) {
		return QString();
	}
	const auto value = (kVersion << 6)
		| ((style.frame & 0x07) << 3)
		| (style.font & 0x07);
	auto result = QString(QChar(kMark));
	for (auto i = kBits - 1; i >= 0; --i) {
		result += QChar(((value >> i) & 1) ? kOne : kZero);
	}
	return result;
}

[[nodiscard]] int Px(int value) {
	return style::ConvertScale(value);
}

[[nodiscard]] QString FrameName(int frame) {
	switch (frame) {
	case 0: return Tr("No frame", "Без рамки");
	case 1: return Tr("Aurora", "Аврора");
	case 2: return Tr("Gold", "Золото");
	case 3: return Tr("Neon", "Неон");
	case 4: return Tr("Fire", "Огонь");
	case 5: return Tr("Ice", "Лёд");
	case 6: return Tr("Glass", "Стекло");
	}
	return QString();
}

[[nodiscard]] QString FontName(int font) {
	switch (font) {
	case 0: return Tr("As in Telegram", "Как в Telegram");
	case 1: return u"Montserrat"_q;
	case 2: return Tr("Serif", "С засечками");
	case 3: return Tr("Monospace", "Моноширинный");
	case 4: return Tr("Italic", "Курсив");
	}
	return QString();
}

void EnsureFonts() {
	static auto done = false;
	if (done) {
		return;
	}
	done = true;
	if (!QFontDatabase::families().contains(u"Montserrat"_q)) {
		for (const auto &path : {
				u":/gui/fonts/Montserrat-Regular.ttf"_q,
				u":/gui/fonts/Montserrat-Italic.ttf"_q,
				u":/gui/fonts/Montserrat-SemiBold.ttf"_q,
				u":/gui/fonts/Montserrat-SemiBoldItalic.ttf"_q,
			}) {
			QFontDatabase::addApplicationFont(path);
		}
	}
}

[[nodiscard]] QString FamilyOf(int font, const QString &base) {
	switch (font) {
	case 1: return u"Montserrat"_q;
#ifdef Q_OS_WIN
	case 2: return u"Georgia"_q;
	case 3: return u"Consolas"_q;
#else // Q_OS_WIN
	case 2: return u"serif"_q;
	case 3: return u"monospace"_q;
#endif // Q_OS_WIN
	}
	return base;
}

[[nodiscard]] style::font FontFor(const style::font &base, int font) {
	EnsureFonts();
	const auto size = base->f.pixelSize();
	auto flags = base->flags();
	if (font == 4) {
		flags |= style::FontFlag::Italic;
	}
	const auto family = FamilyOf(font, base->f.family());
	using Flags = std::decay_t<decltype(flags)>;
	struct Entry {
		int font = 0;
		int size = 0;
		Flags flags{};
		std::unique_ptr<style::owned_font> owned;
	};
	static auto cache = std::vector<Entry>();
	for (const auto &entry : cache) {
		if (entry.font == font
			&& entry.size == size
			&& entry.flags == flags) {
			return entry.owned->font();
		}
	}
	auto owned = std::make_unique<style::owned_font>(family, flags, size);
	const auto result = owned->font();
	cache.push_back({ font, size, flags, std::move(owned) });
	return result;
}

[[nodiscard]] QGradientStops FrameStops(int frame) {
	const auto stops = [](std::initializer_list<const char*> colors) {
		auto result = QGradientStops();
		const auto list = std::vector<const char*>(colors);
		for (auto i = 0; i != int(list.size()); ++i) {
			result.push_back({
				i / float64(list.size() - 1),
				QColor(QString::fromLatin1(list[i])),
			});
		}
		return result;
	};
	switch (frame) {
	case 1: return stops({ "#3DDCFF", "#8A5BFF", "#FF5BC8", "#FFC15B", "#3DDCFF" });
	case 2: return stops({ "#FFF1B5", "#E2B04A", "#9C6B1E", "#F7D774", "#FFF1B5" });
	case 3: return stops({ "#00F0FF", "#00A3FF", "#00F0FF" });
	case 4: return stops({ "#FFD23F", "#FF6B2C", "#FF2D55", "#FF6B2C", "#FFD23F" });
	case 5: return stops({ "#FFFFFF", "#A8E6FF", "#5CC2FF", "#A8E6FF", "#FFFFFF" });
	case 6: return stops({ "#CCFFFFFF", "#33FFFFFF", "#CCFFFFFF" });
	}
	return QGradientStops();
}

void ShowBox(not_null<Window::SessionController*> controller) {
	const auto session = &controller->session();
	const auto self = session->user();
	const auto current = ProfileStyleOf(self);
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		struct State {
			rpl::variable<ProfileStyle> style;
			Ui::PeerUserpicView userpic;
		};
		const auto state = box->lifetime().make_state<State>();
		state->style = current;

		box->setTitle(rpl::single(Tr("Profile look", "Оформление профиля")));
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(Tr(
				"Everyone with HorusGram sees the frame and the font in "
				"your profile. They are kept in your bio with invisible "
				"characters, other apps show the bio as before.",
				"Рамку и шрифт в вашем профиле видят все, у кого "
				"HorusGram. Они хранятся в «О себе» невидимыми символами, "
				"в других приложениях описание выглядит как раньше.")),
			st::boxLabel),
			st::boxRowPadding + style::margins(0, 0, 0, st::boxLittleSkip));

		const auto preview = box->addRow(
			object_ptr<Ui::RpWidget>(box),
			style::margins());
		preview->resize(preview->width(), Px(112));
		preview->paintRequest() | rpl::on_next([=] {
			auto p = Painter(preview);
			auto hq = PainterHighQualityEnabler(p);
			const auto size = Px(64);
			const auto rect = QRect(
				(preview->width() - size) / 2,
				Px(12),
				size,
				size);
			const auto style = state->style.current();
			self->paintUserpic(p, state->userpic, rect.x(), rect.y(), size);
			PaintProfileFrame(p, rect, style.frame);
			const auto font = FontFor(st::semiboldFont, style.font);
			p.setFont(font);
			p.setPen(st::windowBoldFg);
			p.drawText(
				QRect(0, rect.bottom() + Px(14), preview->width(), font->height),
				self->name(),
				style::al_top);
		}, preview->lifetime());
		state->style.changes() | rpl::on_next([=] {
			preview->update();
		}, preview->lifetime());
		session->downloaderTaskFinished() | rpl::on_next([=] {
			preview->update();
		}, preview->lifetime());

		const auto addGroup = [&](
				const QString &title,
				int count,
				int value,
				Fn<QString(int)> name,
				Fn<void(int)> changed) {
			box->addRow(
				object_ptr<Ui::FlatLabel>(box, rpl::single(title), st::boxLabel),
				st::boxRowPadding
					+ style::margins(0, st::boxLittleSkip, 0, st::boxLittleSkip));
			const auto group = std::make_shared<Ui::RadiobuttonGroup>(value);
			for (auto i = 0; i != count; ++i) {
				box->addRow(
					object_ptr<Ui::Radiobutton>(
						box,
						group,
						i,
						name(i),
						st::defaultBoxCheckbox),
					st::boxRowPadding
						+ style::margins(0, 0, 0, st::boxLittleSkip));
			}
			group->setChangedCallback(changed);
		};
		addGroup(
			Tr("Frame of the photo", "Рамка фото"),
			kFrames,
			current.frame,
			FrameName,
			[=](int value) {
				auto style = state->style.current();
				style.frame = value;
				state->style = style;
			});
		addGroup(
			Tr("Font of the name", "Шрифт имени"),
			kFonts,
			current.font,
			FontName,
			[=](int value) {
				auto style = state->style.current();
				style.font = value;
				state->style = style;
			});

		box->addButton(rpl::single(Tr("Save", "Сохранить")), [=] {
			const auto chosen = state->style.current();
			const auto about = StripProfileStyle(self->about()).trimmed()
				+ Encode(chosen);
			const auto limit = self->isPremium()
				? kBioLimitPremium
				: kBioLimit;
			if (about.size() > limit) {
				controller->showToast(Tr(
					"The bio is too long to keep the look, make it a few "
					"characters shorter.",
					"«О себе» слишком длинное, чтобы сохранить оформление: "
					"сократите его на несколько символов."));
				return;
			}
			if (about != self->about()) {
				session->api().saveSelfBio(about);
			}
			controller->showToast(Tr(
				"The look of the profile is saved.",
				"Оформление профиля сохранено."));
			box->closeBox();
		});
		box->addButton(rpl::single(Tr("Cancel", "Отмена")), [=] {
			box->closeBox();
		});
	}));
}

} // namespace

ProfileStyle ProfileStyleFromAbout(const QString &about) {
	const auto mark = about.lastIndexOf(QChar(kMark));
	if (mark < 0 || about.size() < mark + 1 + kBits) {
		return {};
	}
	auto value = 0;
	for (auto i = 0; i != kBits; ++i) {
		const auto ch = about[mark + 1 + i].unicode();
		if (ch == kOne) {
			value = (value << 1) | 1;
		} else if (ch == kZero) {
			value <<= 1;
		} else {
			return {};
		}
	}
	if ((value >> 6) != kVersion) {
		return {};
	}
	auto result = ProfileStyle{
		.frame = (value >> 3) & 0x07,
		.font = value & 0x07,
	};
	if (result.frame >= kFrames) {
		result.frame = 0;
	}
	if (result.font >= kFonts) {
		result.font = 0;
	}
	return result;
}

ProfileStyle ProfileStyleOf(not_null<PeerData*> peer) {
	return peer->isUser()
		? ProfileStyleFromAbout(peer->about())
		: ProfileStyle();
}

QString StripProfileStyle(const QString &about) {
	auto result = QString();
	result.reserve(about.size());
	for (auto i = 0; i != about.size(); ++i) {
		const auto ch = about[i].unicode();
		if (ch != kMark && ch != kZero && ch != kOne) {
			result += about[i];
		}
	}
	return result;
}

void PaintProfileFrame(QPainter &p, const QRect &userpic, int frame) {
	if (frame <= 0 || frame >= kFrames || userpic.width() < Px(24)) {
		return;
	}
	auto hq = PainterHighQualityEnabler(p);
	const auto line = std::max(Px(3) * userpic.width() / Px(100), Px(2));
	const auto gap = float64(line * 2);
	const auto outer = QRectF(userpic).marginsAdded(
		{ gap, gap, gap, gap });
	auto gradient = QConicalGradient(outer.center(), 90.);
	gradient.setStops(FrameStops(frame));
	p.save();
	p.setBrush(Qt::NoBrush);
	if (frame == 3) {
		// Neon glows: a few wider rings, each fainter.
		for (auto i = 3; i != 0; --i) {
			auto glow = QColor(0, 220, 255, 28);
			p.setPen(QPen(glow, line + i * line));
			p.drawEllipse(outer);
		}
	}
	p.setPen(QPen(QBrush(gradient), line));
	p.drawEllipse(outer);
	p.restore();
}

const style::FlatLabel &ProfileTitleStyle(
		not_null<PeerData*> peer,
		const style::FlatLabel &base) {
	const auto font = ProfileStyleOf(peer).font;
	if (!font) {
		return base;
	}
	struct Entry {
		const style::FlatLabel *base = nullptr;
		int font = 0;
		std::unique_ptr<style::FlatLabel> style;
	};
	static auto cache = std::vector<Entry>();
	for (const auto &entry : cache) {
		if (entry.base == &base && entry.font == font) {
			return *entry.style;
		}
	}
	auto style = std::make_unique<style::FlatLabel>(base);
	style->style.font = FontFor(base.style.font, font);
	const auto &result = *style;
	cache.push_back({ &base, font, std::move(style) });
	return result;
}

void ShowProfileStyleBox(not_null<Window::SessionController*> controller) {
	ShowBox(controller);
}

} // namespace HoursGram::Customization
