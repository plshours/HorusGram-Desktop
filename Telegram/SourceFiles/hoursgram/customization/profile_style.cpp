// This is the source code of HorusGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
#include "hoursgram/customization/profile_style.h"

#include "apiwrap.h"
#include "data/data_changes.h"
#include "data/data_channel.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_file_origin.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_photo.h"
#include "data/data_photo_media.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "history/history_item.h"
#include "hoursgram/customization/video_background.h"
#include "hoursgram/music/music_common.h"
#include "main/main_session.h"
#include "settings.h"
#include "ui/image/image.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/userpic_view.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/color_editor.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "styles/style_basic.h"
#include "styles/style_layers.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtGui/QConicalGradient>
#include <QtGui/QFontDatabase>
#include <QtGui/QLinearGradient>
#include <QtGui/QPainterPath>

namespace HoursGram::Customization {
namespace {

using HoursGram::Music::Tr;

// A mark, then the data. The first version wrote bits, one character each;
// the second writes four bits in a character, the variation selectors.
constexpr auto kMark = char16_t(0x2063);
constexpr auto kGiftsMark = char16_t(0x2064);
constexpr auto kZero = char16_t(0x2061);
constexpr auto kOne = char16_t(0x2062);
constexpr auto kNibble = char16_t(0xFE00);
constexpr auto kBitsV1 = 8;
constexpr auto kVersion = 2;

constexpr auto kFrameGradient = 7;
constexpr auto kFrameSolid = 8;
constexpr auto kFrames = 9;

constexpr auto kBioLimit = 70;
constexpr auto kBioLimitPremium = 140;
constexpr auto kMaxBannerSize = int64(32) * 1024 * 1024;

[[nodiscard]] bool IsNibble(char16_t ch) {
	return (ch >= kNibble) && (ch < kNibble + 16);
}

[[nodiscard]] bool IsData(char16_t ch) {
	return (ch == kZero) || (ch == kOne) || IsNibble(ch);
}

struct Font {
	const char *family = nullptr;
	const char *en = nullptr;
	const char *ru = nullptr;
	bool italic = false;
};

// Fonts that most computers have. Where one is missing, the name is drawn
// with the usual font.
const auto kFonts = std::array<Font, 17>{ {
	{ nullptr, "As in Telegram", "Как в Telegram" },
	{ "Montserrat", "Montserrat", "Montserrat" },
#ifdef Q_OS_WIN
	{ "Georgia", "Serif", "С засечками" },
	{ "Consolas", "Monospace", "Моноширинный" },
#else // Q_OS_WIN
	{ "serif", "Serif", "С засечками" },
	{ "monospace", "Monospace", "Моноширинный" },
#endif // Q_OS_WIN
	{ nullptr, "Italic", "Курсив", true },
	{ "Arial Black", "Arial Black", "Arial Black" },
	{ "Impact", "Impact", "Impact" },
	{ "Comic Sans MS", "Comic Sans", "Comic Sans" },
	{ "Trebuchet MS", "Trebuchet", "Trebuchet" },
	{ "Verdana", "Verdana", "Verdana" },
	{ "Times New Roman", "Times New Roman", "Times New Roman" },
	{ "Courier New", "Courier New", "Courier New" },
	{ "Segoe Script", "Handwriting", "Рукописный" },
	{ "Palatino Linotype", "Palatino", "Palatino" },
	{ "Lucida Console", "Lucida Console", "Lucida Console" },
	{ "Gabriola", "Gabriola", "Gabriola" },
	{ "Segoe Print", "Print", "Печатный" },
} };

[[nodiscard]] QString Encode(const ProfileStyle &style) {
	if (style.empty()) {
		return QString();
	}
	auto nibbles = std::vector<int>();
	nibbles.push_back(kVersion);
	nibbles.push_back(style.frame & 0x0F);
	nibbles.push_back((style.font >> 4) & 0x0F);
	nibbles.push_back(style.font & 0x0F);
	if (style.frame >= kFrameGradient) {
		for (const auto color : { style.color1, style.color2 }) {
			nibbles.push_back((color >> 8) & 0x0F);
			nibbles.push_back((color >> 4) & 0x0F);
			nibbles.push_back(color & 0x0F);
		}
	}
	auto banner = std::vector<int>();
	for (auto value = style.banner; value > 0; value >>= 4) {
		banner.insert(begin(banner), int(value & 0x0F));
	}
	nibbles.push_back(int(banner.size()));
	nibbles.insert(end(nibbles), begin(banner), end(banner));

	auto result = QString(QChar(kMark));
	for (const auto nibble : nibbles) {
		result += QChar(char16_t(kNibble + nibble));
	}
	return result;
}

[[nodiscard]] ProfileStyle DecodeV1(const QString &about, int mark) {
	if (about.size() < mark + 1 + kBitsV1) {
		return {};
	}
	auto value = 0;
	for (auto i = 0; i != kBitsV1; ++i) {
		const auto ch = about[mark + 1 + i].unicode();
		if (ch == kOne) {
			value = (value << 1) | 1;
		} else if (ch == kZero) {
			value <<= 1;
		} else {
			return {};
		}
	}
	if ((value >> 6) != 1) {
		return {};
	}
	return {
		.frame = std::min((value >> 3) & 0x07, kFrameGradient - 1),
		.font = std::min(value & 0x07, 4),
	};
}

[[nodiscard]] ProfileStyle DecodeV2(const QString &about, int mark) {
	constexpr auto kMaxNibbles = 64;
	auto nibbles = std::vector<int>();
	for (auto i = mark + 1;
			i < about.size() && int(nibbles.size()) < kMaxNibbles;
			++i) {
		const auto ch = about[i].unicode();
		if (!IsNibble(ch)) {
			break;
		}
		nibbles.push_back(ch - kNibble);
	}
	auto index = 0;
	const auto take = [&]() -> std::optional<int> {
		if (index >= int(nibbles.size())) {
			return std::nullopt;
		}
		return nibbles[index++];
	};
	const auto version = take();
	const auto frame = take();
	const auto fontHigh = take();
	const auto fontLow = take();
	if (!version || *version != kVersion || !frame || !fontHigh || !fontLow) {
		return {};
	}
	auto result = ProfileStyle{
		.frame = (*frame < kFrames) ? *frame : 0,
		.font = (*fontHigh << 4) | *fontLow,
	};
	if (result.font >= int(kFonts.size())) {
		result.font = 0;
	}
	if (*frame >= kFrameGradient) {
		for (auto color : { &result.color1, &result.color2 }) {
			auto value = 0;
			for (auto i = 0; i != 3; ++i) {
				const auto nibble = take();
				if (!nibble) {
					return {};
				}
				value = (value << 4) | *nibble;
			}
			*color = value;
		}
	}
	if (const auto length = take(); length && *length > 0 && *length <= 9) {
		auto banner = int64(0);
		for (auto i = 0; i != *length; ++i) {
			const auto nibble = take();
			if (!nibble) {
				return result;
			}
			banner = (banner << 4) | *nibble;
		}
		result.banner = banner;
	}
	return result;
}

[[nodiscard]] int Px(int value) {
	return style::ConvertScale(value);
}

[[nodiscard]] QColor ColorOf(int rgb) {
	const auto expand = [](int value) {
		return (value << 4) | value;
	};
	return QColor(
		expand((rgb >> 8) & 0x0F),
		expand((rgb >> 4) & 0x0F),
		expand(rgb & 0x0F));
}

[[nodiscard]] int RgbOf(const QColor &color) {
	const auto pack = [](int value) {
		return std::clamp((value + 8) / 17, 0, 15);
	};
	return (pack(color.red()) << 8)
		| (pack(color.green()) << 4)
		| pack(color.blue());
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
	case kFrameGradient: return Tr(
		"My colors, a gradient",
		"Свои цвета, градиент");
	case kFrameSolid: return Tr(
		"My color, one",
		"Свой цвет, один");
	}
	return QString();
}

[[nodiscard]] QString FontName(int font) {
	if (font < 0 || font >= int(kFonts.size())) {
		return QString();
	}
	return Tr(kFonts[font].en, kFonts[font].ru);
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

[[nodiscard]] style::font FontFor(const style::font &base, int font) {
	if (font <= 0 || font >= int(kFonts.size())) {
		return base;
	}
	EnsureFonts();
	const auto &info = kFonts[font];
	const auto size = base->f.pixelSize();
	auto flags = base->flags();
	if (info.italic) {
		flags |= style::FontFlag::Italic;
	}
	const auto family = info.family
		? QString::fromLatin1(info.family)
		: base->f.family();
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

[[nodiscard]] QGradientStops FrameStops(const ProfileStyle &style) {
	const auto stops = [](std::initializer_list<QColor> colors) {
		auto result = QGradientStops();
		const auto list = std::vector<QColor>(colors);
		for (auto i = 0; i != int(list.size()); ++i) {
			result.push_back({ i / float64(list.size() - 1), list[i] });
		}
		return result;
	};
	const auto hex = [](const char *value) {
		return QColor(QString::fromLatin1(value));
	};
	switch (style.frame) {
	case 1: return stops({ hex("#3DDCFF"), hex("#8A5BFF"), hex("#FF5BC8"), hex("#FFC15B"), hex("#3DDCFF") });
	case 2: return stops({ hex("#FFF1B5"), hex("#E2B04A"), hex("#9C6B1E"), hex("#F7D774"), hex("#FFF1B5") });
	case 3: return stops({ hex("#00F0FF"), hex("#00A3FF"), hex("#00F0FF") });
	case 4: return stops({ hex("#FFD23F"), hex("#FF6B2C"), hex("#FF2D55"), hex("#FF6B2C"), hex("#FFD23F") });
	case 5: return stops({ hex("#FFFFFF"), hex("#A8E6FF"), hex("#5CC2FF"), hex("#A8E6FF"), hex("#FFFFFF") });
	case 6: return stops({ hex("#CCFFFFFF"), hex("#33FFFFFF"), hex("#CCFFFFFF") });
	case kFrameGradient: {
		const auto first = ColorOf(style.color1);
		const auto second = ColorOf(style.color2);
		return stops({ first, second, first });
	}
	case kFrameSolid: {
		const auto color = ColorOf(style.color1);
		return stops({ color, color });
	}
	}
	return QGradientStops();
}

// "https://t.me/name/123", "t.me/c/1234567/123" or just "123".
[[nodiscard]] std::optional<int64> ParsePost(const QString &text) {
	const auto trimmed = text.trimmed();
	if (trimmed.isEmpty()) {
		return int64(0);
	}
	static const auto re = QRegularExpression(
		u"^(?:(?:https?://)?(?:t\\.me|telegram\\.me)/(?:c/)?[\\w\\d_]+/)?(\\d{1,10})/?$"_q,
		QRegularExpression::CaseInsensitiveOption);
	const auto match = re.match(trimmed);
	if (!match.hasMatch()) {
		return std::nullopt;
	}
	const auto value = match.captured(1).toLongLong();
	return (value > 0) ? std::make_optional(value) : std::nullopt;
}

void ChooseColor(
		not_null<Window::SessionController*> controller,
		QColor current,
		Fn<void(QColor)> done) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		const auto editor = box->addRow(
			object_ptr<ColorEditor>(box, ColorEditor::Mode::HSL, current));
		const auto save = [=] {
			done(editor->color());
			box->closeBox();
		};
		editor->submitRequests() | rpl::on_next(save, editor->lifetime());
		box->setFocusCallback([=] {
			editor->setInnerFocus();
		});
		box->addButton(rpl::single(Tr("Choose", "Выбрать")), save);
		box->addButton(rpl::single(Tr("Cancel", "Отмена")), [=] {
			box->closeBox();
		});
		box->setWidth(editor->width());
	}));
}

void ShowBox(not_null<Window::SessionController*> controller) {
	const auto session = &controller->session();
	const auto self = session->user();
	auto current = ProfileStyleOf(self);
	if (!current.color1 && !current.color2) {
		current.color1 = 0x5BF;
		current.color2 = 0xF5C;
	}
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		struct State {
			rpl::variable<ProfileStyle> style;
			Ui::PeerUserpicView userpic;
		};
		const auto state = box->lifetime().make_state<State>();
		state->style = current;
		const auto change = [=](Fn<void(ProfileStyle&)> apply) {
			auto style = state->style.current();
			apply(style);
			state->style = style;
		};

		box->setTitle(rpl::single(Tr("Profile look", "Оформление профиля")));
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(Tr(
				"Everyone with HorusGram sees the frame, the font and the "
				"banner of your profile. They are kept in your bio with "
				"invisible characters, other apps show it as before.",
				"Рамку, шрифт и баннер вашего профиля видят все, у кого "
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
			PaintProfileFrame(p, rect, style);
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

		const auto addTitle = [&](const QString &title) {
			box->addRow(
				object_ptr<Ui::FlatLabel>(box, rpl::single(title), st::boxLabel),
				st::boxRowPadding
					+ style::margins(0, st::boxLittleSkip, 0, st::boxLittleSkip));
		};
		const auto addRadios = [&](
				int count,
				int value,
				Fn<QString(int)> name,
				Fn<void(int)> changed) {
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
			group->setChangedCallback(std::move(changed));
		};

		addTitle(Tr("Frame of the photo", "Рамка фото"));
		addRadios(kFrames, current.frame, FrameName, [=](int value) {
			change([&](ProfileStyle &style) { style.frame = value; });
		});
		const auto addColor = [&](bool first) {
			const auto button = box->addRow(
				object_ptr<Ui::SettingsButton>(
					box,
					state->style.value() | rpl::map([=](ProfileStyle style) {
						const auto color = ColorOf(first
							? style.color1
							: style.color2);
						return (first
							? Tr("First color: ", "Первый цвет: ")
							: Tr("Second color: ", "Второй цвет: "))
							+ color.name(QColor::HexRgb).toUpper();
					}),
					st::settingsButtonNoIcon),
				style::margins());
			button->setClickedCallback([=] {
				const auto style = state->style.current();
				ChooseColor(
					controller,
					ColorOf(first ? style.color1 : style.color2),
					[=](QColor color) {
						change([&](ProfileStyle &style) {
							(first ? style.color1 : style.color2)
								= RgbOf(color);
							if (style.frame < kFrameGradient) {
								style.frame = kFrameGradient;
							}
						});
					});
			});
		};
		addColor(true);
		addColor(false);

		addTitle(Tr("Font of the name", "Шрифт имени"));
		addRadios(int(kFonts.size()), current.font, FontName, [=](int value) {
			change([&](ProfileStyle &style) { style.font = value; });
		});

		addTitle(Tr("Banner", "Баннер"));
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(Tr(
				"Post a photo or a video to your personal channel and paste "
				"the link to that post here. Leave it empty for no banner.",
				"Опубликуйте фото или видео в своём личном канале и вставьте "
				"сюда ссылку на этот пост. Пусто — без баннера.")),
			st::boxDividerLabel),
			st::boxRowPadding + style::margins(0, 0, 0, st::boxLittleSkip));
		const auto banner = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			rpl::single(Tr(
				"Link to the post, like t.me/channel/12",
				"Ссылка на пост, например t.me/channel/12")),
			current.banner ? QString::number(current.banner) : QString()));

		box->addButton(rpl::single(Tr("Save", "Сохранить")), [=] {
			auto chosen = state->style.current();
			const auto post = ParsePost(banner->getLastText());
			if (!post) {
				banner->showError();
				return;
			}
			if (*post && !self->personalChannelId()) {
				controller->showToast(Tr(
					"Set a personal channel in your profile first, the "
					"banner is a post of it.",
					"Сначала укажите личный канал в профиле: баннер — это "
					"пост из него."));
				return;
			}
			chosen.banner = *post;
			if (chosen.frame < kFrameGradient) {
				chosen.color1 = chosen.color2 = 0;
			}
			const auto existingGiftsPost = GiftsPostFromAbout(self->about());
			const auto about = StripProfileStyle(self->about()).trimmed()
				+ Encode(chosen)
				+ EncodeGiftsPost(existingGiftsPost);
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
	const auto mark = int(about.lastIndexOf(QChar(kMark)));
	if (mark < 0 || mark + 1 >= about.size()) {
		return {};
	}
	const auto first = about[mark + 1].unicode();
	if (first == kZero || first == kOne) {
		return DecodeV1(about, mark);
	} else if (IsNibble(first)) {
		return DecodeV2(about, mark);
	}
	return {};
}

ProfileStyle ProfileStyleOf(not_null<PeerData*> peer) {
	return peer->isUser()
		? ProfileStyleFromAbout(peer->about())
		: ProfileStyle();
}

QString StripProfileStyle(const QString &about) {
	// Only what follows a mark: the variation selectors of emoji elsewhere
	// in the bio stay where they are.
	auto result = QString();
	result.reserve(about.size());
	for (auto i = 0; i < about.size(); ++i) {
		const auto code = about[i].unicode();
		if (code == kMark || code == kGiftsMark) {
			while (i + 1 < about.size() && IsData(about[i + 1].unicode())) {
				++i;
			}
			continue;
		}
		result += about[i];
	}
	return result;
}

QString EncodeGiftsPost(int64 postId) {
	if (postId <= 0) {
		return QString();
	}
	auto nibbles = std::vector<int>();
	for (auto value = postId; value > 0; value >>= 4) {
		nibbles.insert(begin(nibbles), int(value & 0x0F));
	}
	auto result = QString(QChar(kGiftsMark));
	result += QChar(char16_t(kNibble + (int(nibbles.size()) & 0x0F)));
	for (const auto nibble : nibbles) {
		result += QChar(char16_t(kNibble + nibble));
	}
	return result;
}

int64 GiftsPostFromAbout(const QString &about) {
	const auto mark = int(about.lastIndexOf(QChar(kGiftsMark)));
	if (mark < 0 || mark + 2 >= about.size()) {
		return 0;
	}
	const auto lenCh = about[mark + 1].unicode();
	if (!IsNibble(lenCh)) {
		return 0;
	}
	const auto length = int(lenCh - kNibble);
	if (length <= 0 || length > 9 || mark + 1 + length >= about.size()) {
		return 0;
	}
	auto postId = int64(0);
	for (auto i = 0; i != length; ++i) {
		const auto ch = about[mark + 2 + i].unicode();
		if (!IsNibble(ch)) {
			return 0;
		}
		postId = (postId << 4) | int(ch - kNibble);
	}
	return postId;
}

int64 GiftsPostOf(not_null<PeerData*> peer) {
	return peer->isUser()
		? GiftsPostFromAbout(peer->about())
		: int64(0);
}

QString ReplaceGiftsPostInBio(const QString &about, int64 postId) {
	const auto style = ProfileStyleFromAbout(about);
	return StripProfileStyle(about).trimmed()
		+ Encode(style)
		+ EncodeGiftsPost(postId);
}

void PaintProfileFrame(
		QPainter &p,
		const QRect &userpic,
		const ProfileStyle &style) {
	const auto frame = style.frame;
	if (frame <= 0 || frame >= kFrames || userpic.width() < Px(24)) {
		return;
	}
	auto hq = PainterHighQualityEnabler(p);
	const auto line = std::max(Px(3) * userpic.width() / Px(100), Px(2));
	const auto gap = float64(line * 2);
	const auto outer = QRectF(userpic).marginsAdded(
		{ gap, gap, gap, gap });
	auto gradient = QConicalGradient(outer.center(), 90.);
	gradient.setStops(FrameStops(style));
	p.save();
	p.setBrush(Qt::NoBrush);
	if (frame == 3) {
		// Neon glows: a few wider rings, each fainter.
		for (auto i = 3; i != 0; --i) {
			p.setPen(QPen(QColor(0, 220, 255, 28), line + i * line));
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

void PaintProfileBanner(
		QPainter &p,
		const QRect &rect,
		const QImage &image,
		int radius) {
	if (image.isNull() || rect.isEmpty()) {
		return;
	}
	const auto ratio = image.devicePixelRatio();
	const auto size = (QSizeF(image.size()) / ratio).scaled(
		QSizeF(rect.size()),
		Qt::KeepAspectRatioByExpanding);
	const auto target = QRectF(
		rect.x() + (rect.width() - size.width()) / 2.,
		rect.y() + (rect.height() - size.height()) / 2.,
		size.width(),
		size.height());
	auto path = QPainterPath();
	// Round on top only, like the profile itself.
	path.addRoundedRect(
		QRectF(rect) + QMarginsF(0, 0, 0, radius + 1),
		radius,
		radius);
	p.save();
	p.setClipPath(path, Qt::IntersectClip);
	p.setRenderHint(QPainter::SmoothPixmapTransform);
	p.drawImage(target, image);
	auto shade = QLinearGradient(rect.topLeft(), rect.bottomLeft());
	shade.setColorAt(0., QColor(0, 0, 0, 40));
	shade.setColorAt(0.55, QColor(0, 0, 0, 90));
	shade.setColorAt(1., QColor(0, 0, 0, 170));
	p.fillRect(rect, shade);
	p.restore();
}

ProfileBanner::ProfileBanner(not_null<UserData*> user)
: _user(user) {
	using Flag = Data::PeerUpdate::Flag;
	_user->session().changes().peerFlagsValue(
		_user,
		Flag::About | Flag::PersonalChannel | Flag::FullInfo
	) | rpl::on_next([=] {
		refresh();
	}, _lifetime);
}

ProfileBanner::~ProfileBanner() = default;

const QImage &ProfileBanner::frame() const {
	if (_loop && !_loop->frame().isNull()) {
		return _loop->frame();
	}
	return _still;
}

rpl::producer<> ProfileBanner::updates() const {
	return _updates.events();
}

void ProfileBanner::refresh() {
	const auto msgId = ProfileStyleOf(_user).banner;
	const auto channelId = _user->personalChannelId();
	if (msgId == _msgId && channelId == _channelId) {
		return;
	}
	_msgId = msgId;
	_channelId = channelId;
	_itemId = FullMsgId();
	_photo = nullptr;
	_document = nullptr;
	_loop = nullptr;
	_loading.destroy();
	const auto had = !_still.isNull();
	_still = QImage();
	if (had) {
		_updates.fire({});
	}
	if (_msgId && _channelId) {
		resolve();
	}
}

void ProfileBanner::resolve() {
	const auto session = &_user->session();
	const auto channel = session->data().channel(_channelId);
	const auto msgId = MsgId(_msgId);
	if (const auto item = session->data().message(channel, msgId)) {
		loadFrom(item->fullId());
		return;
	}
	const auto wanted = std::make_pair(_channelId, _msgId);
	session->api().requestMessageData(channel, msgId, crl::guard(this, [=] {
		if (std::make_pair(_channelId, _msgId) != wanted) {
			return;
		}
		const auto session = &_user->session();
		const auto channel = session->data().channel(_channelId);
		if (const auto item = session->data().message(channel, msgId)) {
			loadFrom(item->fullId());
		}
	}));
}

void ProfileBanner::loadFrom(FullMsgId itemId) {
	const auto session = &_user->session();
	const auto item = session->data().message(itemId);
	const auto media = item ? item->media() : nullptr;
	if (!media) {
		return;
	}
	_itemId = itemId;
	if (const auto photo = media->photo()) {
		_photo = photo->createMediaView();
		_photo->wanted(Data::PhotoSize::Large, itemId);
	} else if (const auto document = media->document()) {
		if (!(document->isVideoFile() || document->isAnimation())
			|| document->size > kMaxBannerSize) {
			return;
		}
		_document = document->createMediaView();
		_document->thumbnailWanted(itemId);
		document->save(itemId, QString());
	} else {
		return;
	}
	session->downloaderTaskFinished() | rpl::on_next([=] {
		check();
	}, _loading);
	check();
}

void ProfileBanner::check() {
	if (_photo) {
		if (const auto image = _photo->image(Data::PhotoSize::Large)) {
			_still = image->original();
			// The subscription stays till the next refresh, with nothing
			// more to wait for it does nothing.
			_photo = nullptr;
			_updates.fire({});
		} else if (_still.isNull()) {
			if (const auto small = _photo->image(Data::PhotoSize::Thumbnail)) {
				_still = small->original();
				_updates.fire({});
			}
		}
		return;
	} else if (!_document) {
		return;
	}
	if (_still.isNull()) {
		if (const auto thumbnail = _document->thumbnail()) {
			_still = thumbnail->original();
			_updates.fire({});
		}
	}
	if (!_document->loaded()) {
		return;
	}
	const auto document = _document->owner();
	auto path = document->filepath(true);
	if (path.isEmpty()) {
		const auto bytes = _document->bytes();
		if (bytes.isEmpty()) {
			return;
		}
		const auto folder = cWorkingDir() + u"tdata/hoursgram_banners/"_q;
		QDir().mkpath(folder);
		path = folder + QString::number(document->id) + u".mp4"_q;
		if (!QFile::exists(path)) {
			auto file = QSaveFile(path);
			if (!file.open(QIODevice::WriteOnly)
				|| file.write(bytes) != bytes.size()
				|| !file.commit()) {
				return;
			}
			// Keep the banner cache bounded on disk.
			constexpr auto kMaxBannerCacheBytes = qint64(256) * 1024 * 1024;
			const auto entries = QDir(folder).entryInfoList(
				{ u"*.mp4"_q },
				QDir::Files,
				QDir::Time);
			auto total = qint64(0);
			for (const auto &info : entries) {
				total += info.size();
				if (total > kMaxBannerCacheBytes
					&& info.absoluteFilePath() != path) {
					QFile::remove(info.absoluteFilePath());
				}
			}
		}
	}
	_document = nullptr;
	play(path);
}

void ProfileBanner::play(const QString &path) {
	auto loop = std::make_unique<MediaLoop>(path);
	if (!loop->valid()) {
		return;
	}
	_loop = std::move(loop);
	_loop->updates() | rpl::on_next([=] {
		_updates.fire({});
	}, _lifetime);
}

void ShowProfileStyleBox(not_null<Window::SessionController*> controller) {
	ShowBox(controller);
}

} // namespace HoursGram::Customization
