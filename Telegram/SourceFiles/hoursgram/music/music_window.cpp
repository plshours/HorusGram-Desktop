/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "hoursgram/music/music_window.h"

#include "apiwrap.h"
#include "base/call_delayed.h"
#include "base/flat_map.h"
#include "base/flat_set.h"
#include "base/random.h"
#include "base/timer.h"
#include "base/unique_qptr.h"
#include "base/weak_ptr.h"
#include "core/file_utilities.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_file_click_handler.h"
#include "data/data_file_origin.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "history/history_item.h"
#include "hoursgram/music/music_common.h"
#include "hoursgram/music/music_customization.h"
#include "hoursgram/music/music_lyrics_loader.h"
#include "hoursgram/music/music_lyrics_online.h"
#include "hoursgram/music/music_equalizer.h"
#include "ui/layers/generic_box.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "media/media_common.h"
#include "styles/style_media_player.h"
#include "hoursgram/music/music_dialogs.h"
#include "hoursgram/music/music_playlists.h"
#include "hoursgram/music/music_playlists_box.h"
#include "hoursgram/music/music_queue.h"
#include "hoursgram/music/music_soundcloud.h"
#include "hoursgram/music/music_sources.h"
#include "hoursgram/music/music_wave.h"
#include "hoursgram/rust/horus_rust_bridge.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "media/audio/media_audio.h"
#include "media/player/media_player_instance.h"
#include "ui/effects/animation_value.h"
#include "ui/effects/animations.h"
#include "ui/effects/ripple_animation.h"
#include "ui/image/image.h"
#include "ui/image/image_prepare.h"
#include "hoursgram/customization/video_background.h"
#include "ui/layers/show.h"
#include "ui/text/format_values.h"
#include "ui/text/text_options.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/continuous_sliders.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/widgets/scroll_area.h"
#include "ui/wrap/padding_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "ui/painter.h"
#include "ui/ui_utility.h"
#include "base/event_filter.h"
#include "chat_helpers/compose/compose_show.h"
#include "mainwidget.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"

#include "styles/style_hoursgram_music.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_widgets.h"

#include <QtCore/QFile>
#include <QtCore/QLocale>
#include <QtCore/QPointer>
#include <QtGui/QCursor>
#include <QtGui/QFontMetrics>
#include <QtGui/QLinearGradient>
#include <QtGui/QPainterPath>
#include <QtGui/QScreen>
#include <QtWidgets/QApplication>

#include <cmath>

namespace HoursGram::Music {
namespace {

constexpr auto kType = AudioMsgId::Type::Song;
constexpr auto kSlideDuration = crl::time(280);
constexpr auto kHoverDuration = crl::time(170);
constexpr auto kSelectDuration = crl::time(260);
constexpr auto kPopDuration = crl::time(320);
constexpr auto kCoverDuration = crl::time(420);
constexpr auto kLyricsScrollDuration = crl::time(450);
constexpr auto kLyricsManualPause = crl::time(3500);
constexpr auto kLyricsWaitOnline = crl::time(8000);
constexpr auto kSearchDelay = crl::time(450);
constexpr auto kNewBadgeDays = 14;
constexpr auto kMaxFreshCards = 24;
constexpr auto kHeroCovers = 4;
constexpr auto kPi = 3.14159265358979323846;

[[nodiscard]] Media::Player::Instance *Player() {
	return Media::Player::instance();
}

// The cards of the music section take a little of the color of the cover
// that plays, and slide to the next one when the track changes. Never
// destroyed: an animation must not outlive the animation manager.
constexpr auto kTintDuration = crl::time(450);

struct TintState {
	QColor shown = QColor(0, 0, 0, 0);
	QColor from = QColor(0, 0, 0, 0);
	QColor to = QColor(0, 0, 0, 0);
	Ui::Animations::Simple animation;
	rpl::event_stream<> changes;
};

[[nodiscard]] TintState &Tint() {
	static const auto result = new TintState();
	return *result;
}

// Below the first one a cover is taken for black and white, from the second
// one for a colorful one. The saturation would not tell them apart: it is high
// for almost black pixels of any hue, which the compression leaves behind.
constexpr auto kCoverGrayChroma = 0.05;
constexpr auto kCoverColorChroma = 0.14;
constexpr auto kCoverMinSaturation = 0.25f;

[[nodiscard]] float64 Chroma(const QColor &color) {
	const auto r = color.redF(), g = color.greenF(), b = color.blueF();
	return std::max({ r, g, b }) - std::min({ r, g, b });
}

// The average color of the cover, weighted to its colorful parts, with a
// calm saturation and a dark lightness, so white text stays readable. A cover
// without colors gives a gray.
[[nodiscard]] QColor CoverTint(const QImage &image) {
	if (image.isNull()) {
		return QColor(0, 0, 0, 0);
	}
	if (const auto rustTint = HoursGram::Rust::ExtractCoverTint(image)) {
		return *rustTint;
	}
	const auto small = image.scaled(
		12,
		12,
		Qt::IgnoreAspectRatio,
		Qt::SmoothTransformation
	).convertToFormat(QImage::Format_ARGB32);
	auto r = 0., g = 0., b = 0., total = 0.;
	for (auto y = 0; y != small.height(); ++y) {
		for (auto x = 0; x != small.width(); ++x) {
			const auto color = QColor::fromRgba(small.pixel(x, y));
			const auto weight = 0.1 + Chroma(color) * 2.;
			r += color.redF() * weight;
			g += color.greenF() * weight;
			b += color.blueF() * weight;
			total += weight;
		}
	}
	if (total <= 0.) {
		return QColor(0, 0, 0, 0);
	}
	const auto average = QColor::fromRgbF(
		float(r / total),
		float(g / total),
		float(b / total));
	auto hue = 0.f, saturation = 0.f, lightness = 0.f;
	average.getHslF(&hue, &saturation, &lightness);
	const auto colorful = float(std::clamp(
		(Chroma(average) - kCoverGrayChroma)
			/ (kCoverColorChroma - kCoverGrayChroma),
		0.,
		1.));
	return QColor::fromHslF(
		std::max(hue, 0.f),
		std::clamp(saturation * 1.2f, kCoverMinSaturation, 0.6f) * colorful,
		0.42f);
}

void SetTintFrom(const QImage &image) {
	auto &tint = Tint();
	const auto target = CoverTint(image);
	if (tint.to == target) {
		return;
	}
	tint.from = tint.shown;
	tint.to = target;
	tint.animation.stop();
	tint.animation.start([] {
		auto &tint = Tint();
		tint.shown = anim::color(
			tint.from,
			tint.to,
			tint.animation.value(1.));
		tint.changes.fire({});
	}, 0., 1., kTintDuration, anim::easeOutCubic);
}

[[nodiscard]] QColor Tinted(QColor base, float64 strength) {
	const auto &tint = Tint().shown;
	if (tint.alpha() == 0) {
		return base;
	}
	auto opaque = tint;
	opaque.setAlpha(255);
	return anim::color(base, opaque, strength * tint.alphaF());
}

// HORUSGRAM_DESIGN.md: with Graphite the music is glass, the way iOS draws
// it: panels of a light veil with a bright edge over a blurred picture of
// the client and of the video behind the chats.
[[nodiscard]] bool Glass() {
	return Ui::HoursGramGraphite();
}

// The page behind the music is blurred only a little, so it does not look
// like soap; the panels of glass blur what lies under them much stronger,
// the way real frosted glass does. This is that stronger picture, of the
// size of the host scaled down, and the veil the host lays over it.
struct Frost {
	QPointer<QWidget> host;
	QImage image;
	int veil = 0;
};

[[nodiscard]] Frost &GlassFrost() {
	static auto result = Frost();
	return result;
}

// Draws the part of the frost that lies under the rectangle, when the
// painter paints a widget inside the host.
void PaintFrost(QPainter &p, const QRectF &rect, float64 radius) {
	const auto &frost = GlassFrost();
	const auto host = frost.host.data();
	const auto widget = dynamic_cast<QWidget*>(p.device());
	if (!host
		|| !widget
		|| frost.image.isNull()
		|| host->width() <= 0
		|| host->height() <= 0
		|| (widget != host && !host->isAncestorOf(widget))) {
		return;
	}
	const auto offset = QPointF(widget->mapTo(host, QPoint()));
	const auto scaleX = frost.image.width() / float64(host->width());
	const auto scaleY = frost.image.height() / float64(host->height());
	const auto where = rect.translated(offset);
	const auto source = QRectF(
		where.x() * scaleX,
		where.y() * scaleY,
		where.width() * scaleX,
		where.height() * scaleY);
	auto path = QPainterPath();
	path.addRoundedRect(rect, radius, radius);
	p.save();
	p.setClipPath(path, Qt::IntersectClip);
	p.setRenderHint(QPainter::SmoothPixmapTransform);
	p.drawImage(rect, frost.image, source);
	p.fillRect(rect, QColor(8, 8, 10, frost.veil));
	auto tint = Tint().shown;
	if (tint.alpha() > 0) {
		tint.setAlpha(36);
		p.fillRect(rect, tint);
	}
	p.restore();
}

void PaintGlass(
		QPainter &p,
		QRectF rect,
		float64 radius,
		float64 strength = 1.) {
	auto hq = PainterHighQualityEnabler(p);
	PaintFrost(p, rect, radius);
	const auto dpr = p.device()
		? std::clamp(p.device()->devicePixelRatioF(), 1.0, 3.0)
		: 1.0;
	const auto w = int(std::ceil(rect.width() * dpr));
	const auto h = int(std::ceil(rect.height() * dpr));
	if (HoursGram::Rust::IsLoaded() && w > 2 && h > 2 && w <= 2400 && h <= 1600) {
		const auto line = style::ConvertScaleExact(1.) * dpr;
		thread_local QImage glassBuf;
		if (glassBuf.width() != w
			|| glassBuf.height() != h
			|| glassBuf.format() != QImage::Format_ARGB32_Premultiplied) {
			glassBuf = QImage(w, h, QImage::Format_ARGB32_Premultiplied);
		} else {
			glassBuf.detach();
		}
		glassBuf.setDevicePixelRatio(dpr);
		if (HoursGram::Rust::RenderGlassPanel(
				glassBuf,
				float(radius * dpr),
				Tint().shown,
				float(strength),
				float(line))) {
			p.drawImage(rect, glassBuf);
			return;
		}
	}
	p.setPen(Qt::NoPen);
	p.setBrush(QColor(255, 255, 255, int(16 * strength)));
	p.drawRoundedRect(rect, radius, radius);

	// Light falls from above: the upper part is a little brighter.
	auto shine = QLinearGradient(rect.topLeft(), rect.bottomLeft());
	shine.setColorAt(0., QColor(255, 255, 255, int(18 * strength)));
	shine.setColorAt(0.45, QColor(255, 255, 255, 0));
	p.setBrush(shine);
	p.drawRoundedRect(rect, radius, radius);

	const auto line = style::ConvertScaleExact(1.);
	const auto half = line / 2.;
	auto edge = QLinearGradient(rect.topLeft(), rect.bottomLeft());
	edge.setColorAt(0., QColor(255, 255, 255, int(34 * strength)));
	edge.setColorAt(1., QColor(255, 255, 255, int(10 * strength)));
	p.setPen(QPen(QBrush(edge), line));
	p.setBrush(Qt::NoBrush);
	p.drawRoundedRect(
		rect.marginsRemoved({ half, half, half, half }),
		std::max(radius - half, 0.),
		std::max(radius - half, 0.));
}

[[nodiscard]] QColor GlassHover(float64 strength) {
	return QColor(255, 255, 255, int(std::clamp(strength, 0., 1.) * 26));
}

[[nodiscard]] QColor CardColor() {
	return Tinted(anim::color(st::windowBg, st::windowBgOver, 0.55), 0.22);
}

[[nodiscard]] QColor PageColor() {
	return Tinted(st::windowBg->c, 0.12);
}

// What is blue in the theme, the buttons, the chosen item, the sliders,
// takes a refined tint of the cover: clean luminance and calm saturation
// so it stays harmonious and readable over dark glass.
[[nodiscard]] QColor AccentColor() {
	const auto &tint = Tint().shown;
	if (tint.alpha() == 0) {
		return st::windowBgActive->c;
	}
	auto hue = 0.f, saturation = 0.f, lightness = 0.f;
	tint.getHslF(&hue, &saturation, &lightness);
	// A gray cover keeps the accent neutral/theme-matched.
	const auto colorful = std::clamp(saturation / kCoverMinSaturation, 0.f, 1.f);
	const auto accent = QColor::fromHslF(
		std::max(hue, 0.f),
		std::clamp(saturation, 0.36f, 0.58f) * colorful,
		0.56f);
	return anim::color(st::windowBgActive->c, accent, tint.alphaF() * 0.85);
}

void TintButton(not_null<Ui::RoundButton*> button, bool primary) {
	const auto apply = [=] {
		button->setBrushOverride(QBrush(primary
			? AccentColor()
			: Glass()
			? QColor(255, 255, 255, 28)
			: Tinted(st::windowBgOver->c, 0.3)));
		button->update();
	};
	Tint().changes.events() | rpl::on_next(apply, button->lifetime());
	apply();
}

void TintSlider(not_null<Ui::MediaSlider*> slider) {
	const auto apply = [=] {
		const auto accent = AccentColor();
		slider->setColorOverrides({
			.activeFg = accent,
			.seekFg = accent,
			.inactiveFg = Glass()
				? QColor(255, 255, 255, 42)
				: st::windowBgRipple->c,
		});
		slider->update();
	};
	Tint().changes.events() | rpl::on_next(apply, slider->lifetime());
	apply();
}

[[nodiscard]] int SectionOrder(Section section, uint64 playlistId) {
	switch (section) {
	case Section::Home: return 0;
	case Section::Search: return 1;
	case Section::Saved: return 2;
	case Section::NowPlaying: return 3;
	case Section::Playlist: return 4 + int(playlistId % 100000);
	}
	return 0;
}

// How a track of a list relates to what the player does right now. A chart
// song has no file until the queue finds one, so it counts as the current
// one while the queue looks it up and after it starts playing.
struct PlayState {
	bool current = false;
	bool playing = false;
	bool loading = false;

	friend inline bool operator==(PlayState, PlayState) = default;
};

[[nodiscard]] bool SameChart(const ChartTrack &a, const ChartTrack &b) {
	return !a.title.isEmpty()
		&& (a.title == b.title)
		&& (a.artist == b.artist);
}

[[nodiscard]] PlayState ComputeState(const QueueTrack &track) {
	auto result = PlayState();
	const auto current = Player()->current(kType);
	const auto &queue = Queue::Instance();
	const auto index = queue.index();
	const auto queued = (index >= 0 && index < int(queue.tracks().size()))
		? &queue.tracks()[index]
		: nullptr;
	if (track.resolved()) {
		result.current = (current.audio() == track.audio.audio())
			&& (current.contextId() == track.audio.contextId());
	} else if (queued && SameChart(queued->chart, track.chart)) {
		result.loading = queue.resolving();
		result.current = result.loading
			|| (queued->resolved()
				&& (current.audio() == queued->audio.audio()));
	}
	if (result.current && !result.loading) {
		const auto state = Player()->getState(kType);
		result.playing = (state.id == current)
			&& Media::Player::ShowPauseIcon(state.state);
	}
	return result;
}

void ActivateTrack(
		not_null<Main::Session*> session,
		std::vector<QueueTrack> list,
		int index) {
	if (index < 0 || index >= int(list.size())) {
		return;
	}
	const auto state = ComputeState(list[index]);
	if (state.loading) {
		return;
	} else if (state.current) {
		Player()->playPause(kType);
		return;
	}
	Queue::Instance().start(session, std::move(list), index);
}

[[nodiscard]] QString FormatReleased(const QDate &date) {
	if (!date.isValid()) {
		return QString();
	}
	const auto locale = UsesRussian()
		? QLocale(QLocale::Russian)
		: QLocale(QLocale::English);
	return locale.toString(date, u"d MMM"_q);
}

[[nodiscard]] bool IsNew(const ChartTrack &track) {
	return track.released.isValid()
		&& (track.released >= QDate::currentDate().addDays(-kNewBadgeDays));
}

[[nodiscard]] QString TitleOf(const QueueTrack &track) {
	return track.resolved()
		? TrackTitle(track.audio.audio())
		: track.chart.title;
}

[[nodiscard]] QString PerformerOf(const QueueTrack &track) {
	return track.resolved()
		? TrackPerformer(track.audio.audio())
		: track.chart.artist;
}

[[nodiscard]] QueueTrack FromAudio(const AudioMsgId &audio) {
	return { .audio = audio };
}

// The track that plays, as the list it plays from knows it: a song of the
// charts or of SoundCloud brings the address of its cover along, which the
// file found or downloaded for it does not have.
[[nodiscard]] QueueTrack FromPlaying(const AudioMsgId &audio) {
	const auto &queue = Queue::Instance();
	const auto index = queue.index();
	const auto &tracks = queue.tracks();
	if (queue.owns(audio) && index >= 0 && index < int(tracks.size())) {
		auto result = tracks[index];
		result.audio = audio;
		return result;
	}
	return FromAudio(audio);
}

[[nodiscard]] QueueTrack FromChart(const ChartTrack &chart) {
	return { .chart = chart };
}

[[nodiscard]] QString UpgradeScArtwork(const QString &url) {
	auto result = url;
	result.replace(u"-large."_q, u"-t500x500."_q);
	return result;
}

[[nodiscard]] QueueTrack FromSoundCloud(const ScTrack &sc) {
	return {
		.chart = {
			.title = sc.title,
			.artist = sc.artist,
			.artworkUrl = UpgradeScArtwork(sc.artworkUrl),
		},
		.soundcloud = std::make_shared<ScTrack>(sc),
	};
}

void PaintEqualizer(
		QPainter &p,
		QRect rect,
		const QColor &color,
		bool animated) {
	constexpr auto kBars = 4;
	const auto bar = st::hoursgramMusicRowEqWidth;
	const auto skip = st::hoursgramMusicRowEqSkip;
	const auto full = st::hoursgramMusicRowEqHeight;
	const auto total = kBars * bar + (kBars - 1) * skip;
	auto x = rect.x() + (rect.width() - total) / 2;
	const auto bottom = rect.y() + (rect.height() + full) / 2;
	const auto now = crl::now();
	auto hq = PainterHighQualityEnabler(p);
	p.setPen(Qt::NoPen);
	p.setBrush(color);
	for (auto i = 0; i != kBars; ++i) {
		const auto phase = animated
			? (0.5 + 0.5 * std::sin(now / 130. + i * 1.9))
			: (0.3 + 0.15 * i);
		const auto height = std::max(
			float64(bar),
			full * (0.2 + 0.8 * phase));
		p.drawRoundedRect(
			QRectF(x, bottom - height, bar, height),
			bar / 2.,
			bar / 2.);
		x += bar + skip;
	}
}

// Cover art of a track: the thumbnail the audio file carries, or the image
// of the chart entry. Prepared once for the size it is drawn at, so a long
// list does not scale images on every repaint.
class Artwork final : public base::has_weak_ptr {
public:
	explicit Artwork(Fn<void()> repaint, bool animateVideo = false);

	void setTrack(const QueueTrack &track);
	void clear();

	[[nodiscard]] bool hasImage() const;
	[[nodiscard]] QImage original() const;
	void paint(
		QPainter &p,
		QRect rect,
		int radius,
		const style::icon &fallback,
		QColor fallbackBg);

private:
	void applyTrack();
	void applyCustomCover(const QString &path, bool isVideo);
	void clearCustomCover();
	void setDocument(not_null<DocumentData*> document, FullMsgId origin);
	void setUrl(const QString &url);
	void prepareThumbnail();
	void setOriginal(QImage image, bool blurred);

	Fn<void()> _repaint;
	bool _animateVideo = false;
	QueueTrack _track;
	bool _hasTrack = false;
	std::shared_ptr<Data::DocumentMedia> _media;
	DocumentData *_document = nullptr;
	QString _url;
	QString _customPath;
	std::unique_ptr<HoursGram::Customization::MediaLoop> _customMedia;
	rpl::lifetime _customUpdates;
	QImage _original;
	bool _blurred = false;
	QPixmap _cache;
	QSize _cacheSize;
	int _cacheRadius = -1;
	rpl::lifetime _downloading;
	rpl::lifetime _customWatch;

};

Artwork::Artwork(Fn<void()> repaint, bool animateVideo)
: _repaint(std::move(repaint))
, _animateVideo(animateVideo) {
	PlayerCustomization::Instance().changes(
	) | rpl::on_next([=] {
		if (_hasTrack) {
			applyTrack();
		}
	}, _customWatch);
}

void Artwork::clearCustomCover() {
	_customUpdates.destroy();
	_customMedia = nullptr;
	_customPath = QString();
}

void Artwork::clear() {
	_hasTrack = false;
	_track = QueueTrack();
	clearCustomCover();
	_media = nullptr;
	_document = nullptr;
	_url = QString();
	_downloading.destroy();
	setOriginal(QImage(), false);
}

void Artwork::setTrack(const QueueTrack &track) {
	_track = track;
	_hasTrack = true;
	applyTrack();
}

void Artwork::applyCustomCover(const QString &path, bool isVideo) {
	if (_customPath == path && (_customMedia || !_original.isNull())) {
		return;
	}
	clearCustomCover();
	_media = nullptr;
	_document = nullptr;
	_url = QString();
	_downloading.destroy();
	_customPath = path;

	if (!isVideo) {
		auto img = QImage(path);
		if (!img.isNull()) {
			setOriginal(std::move(img), false);
			return;
		}
	}
	auto loop = std::make_unique<HoursGram::Customization::MediaLoop>(path);
	if (!loop->valid()) {
		return;
	}
	_customMedia = std::move(loop);
	_customMedia->updates() | rpl::on_next([=] {
		if (!_customMedia) {
			return;
		}
		if (!_animateVideo && !_customMedia->frame().isNull()) {
			auto snap = _customMedia->frame();
			_customUpdates.destroy();
			_customMedia = nullptr;
			setOriginal(std::move(snap), false);
			return;
		}
		if (_repaint) {
			_repaint();
		}
	}, _customUpdates);
	if (!_customMedia->frame().isNull()) {
		if (!_animateVideo) {
			auto snap = _customMedia->frame();
			_customUpdates.destroy();
			_customMedia = nullptr;
			setOriginal(std::move(snap), false);
		} else if (_repaint) {
			_repaint();
		}
	}
}

void Artwork::applyTrack() {
	const auto custom = PlayerCustomization::Instance().trackCustom(_track);
	if (!custom.coverPath.isEmpty()) {
		applyCustomCover(custom.coverPath, custom.coverIsVideo);
		return;
	}
	if (!_customPath.isEmpty()) {
		clearCustomCover();
		_media = nullptr;
		_document = nullptr;
		_url = QString();
		_downloading.destroy();
		setOriginal(QImage(), false);
	}
	if (const auto document = _track.audio.audio()) {
		if (_document != document) {
			_media = nullptr;
			_document = nullptr;
			_url = QString();
			_downloading.destroy();
			setOriginal(QImage(), false);
			setDocument(document, _track.audio.contextId());
		}
		if (_original.isNull() && !_track.chart.artworkUrl.isEmpty()) {
			setUrl(_track.chart.artworkUrl);
		}
	} else if (_url != _track.chart.artworkUrl || _document) {
		_media = nullptr;
		_document = nullptr;
		_url = QString();
		_downloading.destroy();
		setOriginal(QImage(), false);
		setUrl(_track.chart.artworkUrl);
	}
}

void Artwork::setDocument(
		not_null<DocumentData*> document,
		FullMsgId origin) {
	_document = document;
	// hasThumbnail() is false for a song while its cover is only possible,
	// and that is most of the songs: the server is asked for it and the
	// answer comes later, to the media view that is there by that time.
	if (!document->thumbnailLocation().valid()
		|| document->thumbnailFailed()) {
		return;
	}
	_media = document->createMediaView();
	_media->thumbnailWanted(Data::FileOriginMessage(origin));
	prepareThumbnail();
	if (_blurred || _original.isNull()) {
		document->session().downloaderTaskFinished(
		) | rpl::on_next([=] {
			prepareThumbnail();
			if (!_original.isNull() && !_blurred) {
				_downloading.destroy();
			}
		}, _downloading);
	}
}

void Artwork::setUrl(const QString &url) {
	_url = url;
	if (url.isEmpty()) {
		return;
	}
	LoadArtwork(url, crl::guard(this, [=](QImage image) {
		if (_url == url && _customPath.isEmpty() && (_original.isNull() || _blurred)) {
			setOriginal(std::move(image), false);
		}
	}));
}

void Artwork::prepareThumbnail() {
	if (!_media || !_customPath.isEmpty()) {
		return;
	}
	const auto full = _media->thumbnail();
	const auto source = full ? full : _media->thumbnailInline();
	if (!source || (!full && !_original.isNull())) {
		return;
	}
	setOriginal(source->original(), !full);
}

void Artwork::setOriginal(QImage image, bool blurred) {
	_original = std::move(image);
	_blurred = blurred;
	_cache = QPixmap();
	_cacheSize = QSize();
	if (_repaint) {
		_repaint();
	}
}

bool Artwork::hasImage() const {
	return (_customMedia && !_customMedia->frame().isNull())
		|| !_original.isNull();
}

QImage Artwork::original() const {
	if (_customMedia && !_customMedia->frame().isNull()) {
		return _customMedia->frame();
	}
	return _original;
}

void Artwork::paint(
		QPainter &p,
		QRect rect,
		int radius,
		const style::icon &fallback,
		QColor fallbackBg) {
	if (rect.isEmpty()) {
		return;
	}
	if (_customMedia && !_customMedia->frame().isNull()) {
		const auto &frame = _customMedia->frame();
		p.save();
		auto hq = PainterHighQualityEnabler(p);
		auto clipPath = QPainterPath();
		clipPath.addRoundedRect(QRectF(rect), radius, radius);
		p.setClipPath(clipPath);
		const auto fw = float64(frame.width());
		const auto fh = float64(frame.height());
		const auto rw = float64(rect.width());
		const auto rh = float64(rect.height());
		if (fw > 0. && fh > 0.) {
			const auto scale = std::max(rw / fw, rh / fh);
			const auto dw = fw * scale;
			const auto dh = fh * scale;
			const auto target = QRectF(
				rect.x() + (rw - dw) * 0.5,
				rect.y() + (rh - dh) * 0.5,
				dw,
				dh);
			p.drawImage(target, frame);
		}
		p.restore();
		return;
	}
	if (_original.isNull()) {
		auto hq = PainterHighQualityEnabler(p);
		p.setPen(Qt::NoPen);
		p.setBrush(fallbackBg);
		p.drawRoundedRect(rect, radius, radius);
		fallback.paint(
			p,
			rect.x() + (rect.width() - fallback.width()) / 2,
			rect.y() + (rect.height() - fallback.height()) / 2,
			rect.x() + rect.width());
		return;
	}
	if (_cache.isNull()
		|| _cacheSize != rect.size()
		|| _cacheRadius != radius) {
		const auto ratio = style::DevicePixelRatio();
		const auto size = rect.size() * ratio;
		const auto scaled = _original.size().scaled(
			size,
			Qt::KeepAspectRatioByExpanding);
		// Prepare() takes the outer size in logical pixels.
		auto args = Images::PrepareArgs{ .outer = rect.size() };
		if (_blurred) {
			args = args.blurred();
		}
		auto image = Images::Prepare(_original, scaled, args);
		image = Images::Round(std::move(image), Images::CornersMask(radius));
		image.setDevicePixelRatio(ratio);
		_cache = Ui::PixmapFromImage(std::move(image));
		_cacheSize = rect.size();
		_cacheRadius = radius;
	}
	p.drawPixmap(rect.topLeft(), _cache);
}

class TrackRow final : public Ui::RippleButton {
public:
	TrackRow(QWidget *parent, QueueTrack track, int number);

	[[nodiscard]] const QueueTrack &track() const {
		return _track;
	}
	void setTrack(QueueTrack track);
	void refreshState();
	void setMenuCallback(Fn<void()> callback);

protected:
	void paintEvent(QPaintEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;
	void onStateChanged(State was, StateChangeSource source) override;
	QImage prepareRippleMask() const override;

private:
	QueueTrack _track;
	int _number = 0;
	QString _title;
	QString _performer;
	QString _side;
	Artwork _artwork;
	object_ptr<Ui::IconButton> _menu;
	Ui::Animations::Simple _over;
	Ui::Animations::Basic _equalizer;
	PlayState _state;
	bool _wasOver = false;

};

TrackRow::TrackRow(QWidget *parent, QueueTrack track, int number)
: RippleButton(parent, st::hoursgramPlaylistRipple)
, _number(number)
, _artwork([=] { update(); })
, _menu(this, st::hoursgramPlaylistMenu) {
	resize(width(), st::hoursgramMusicRowHeight);
	_equalizer.init([=] { update(); });
	_menu->hide();
	setTrack(std::move(track));
}

void TrackRow::setTrack(QueueTrack track) {
	_track = std::move(track);
	_title = TitleOf(_track);
	_performer = PerformerOf(_track);
	if (const auto document = _track.audio.audio()) {
		const auto seconds = document->duration() / 1000;
		_side = (seconds > 0) ? Ui::FormatDurationText(seconds) : QString();
	} else {
		_side = FormatReleased(_track.chart.released);
	}
	_artwork.setTrack(_track);
	refreshState();
	update();
}

void TrackRow::setMenuCallback(Fn<void()> callback) {
	_menu->setClickedCallback(std::move(callback));
	_menu->show();
}

void TrackRow::refreshState() {
	const auto state = ComputeState(_track);
	if (_state == state) {
		return;
	}
	_state = state;
	if (_state.playing || _state.loading) {
		if (!_equalizer.animating()) {
			_equalizer.start();
		}
	} else {
		_equalizer.stop();
	}
	update();
}

void TrackRow::resizeEvent(QResizeEvent *e) {
	_menu->moveToRight(
		st::hoursgramPlaylistMenuSkip,
		(height() - _menu->height()) / 2,
		width());
}

void TrackRow::onStateChanged(State was, StateChangeSource source) {
	RippleButton::onStateChanged(was, source);
	const auto over = isOver();
	if (_wasOver != over) {
		_wasOver = over;
		_over.start(
			[=] { update(); },
			over ? 0. : 1.,
			over ? 1. : 0.,
			kHoverDuration);
	}
}

QImage TrackRow::prepareRippleMask() const {
	return Ui::RippleAnimation::RoundRectMask(
		size(),
		st::hoursgramMusicRowRadius);
}

void TrackRow::paintEvent(QPaintEvent *e) {
	auto p = Painter(this);
	const auto over = _over.value(isOver() ? 1. : 0.);
	const auto radius = st::hoursgramMusicRowRadius;
	if (over > 0. || _state.current) {
		auto hq = PainterHighQualityEnabler(p);
		auto color = Glass()
			? GlassHover(_state.current ? 1. : over)
			: st::windowBgOver->c;
		if (!_state.current && !Glass()) {
			color.setAlphaF(color.alphaF() * over);
		}
		p.setPen(Qt::NoPen);
		p.setBrush(color);
		p.drawRoundedRect(rect(), radius, radius);
	}
	paintRipple(p, 0, 0);

	const auto padding = st::hoursgramMusicRowPadding;
	auto left = padding.left();
	const auto index = QRect(
		left,
		0,
		st::hoursgramMusicRowIndexWidth,
		height());
	if (_state.current) {
		PaintEqualizer(
			p,
			index,
			st::windowActiveTextFg->c,
			_state.playing || _state.loading);
	} else if (_number > 0) {
		p.setPen(st::windowSubTextFg);
		p.setFont(st::hoursgramMusicRowIndex);
		p.drawText(index, QString::number(_number), style::al_center);
	}
	left += index.width();

	const auto size = st::hoursgramMusicRowCover;
	const auto cover = QRect(left, (height() - size) / 2, size, size);
	if (_state.loading) {
		p.setOpacity(p.opacity() * (0.55 + 0.45 * std::sin(crl::now() / 160.)));
	}
	_artwork.paint(
		p,
		cover,
		st::hoursgramMusicRowCoverRadius,
		st::hoursgramMusicRowCoverIcon,
		st::windowBgRipple->c);
	p.setOpacity(1.);
	left += size + st::hoursgramMusicRowCoverSkip;

	const auto menu = _menu->isHidden() ? 0 : _menu->width();
	const auto sideWidth = _side.isEmpty()
		? 0
		: st::hoursgramMusicRowDurationWidth;
	const auto right = padding.right() + menu + sideWidth;
	const auto available = width() - left - right;
	if (available <= 0) {
		return;
	}
	const auto &titleFont = st::hoursgramMusicRowTitle;
	const auto &subFont = st::hoursgramMusicRowSub;
	const auto skip = st::hoursgramMusicRowLinesSkip;
	const auto lines = _performer.isEmpty()
		? titleFont->height
		: (titleFont->height + skip + subFont->height);
	const auto titleTop = (height() - lines) / 2;
	p.setPen(_state.current ? st::windowActiveTextFg : st::windowBoldFg);
	p.setFont(titleFont);
	p.drawTextLeft(
		left,
		titleTop,
		width(),
		titleFont->elided(_title, available));
	p.setPen(st::windowSubTextFg);
	p.setFont(subFont);
	if (!_performer.isEmpty()) {
		p.drawTextLeft(
			left,
			titleTop + titleFont->height + skip,
			width(),
			subFont->elided(_performer, available));
	}
	if (sideWidth) {
		p.drawText(
			QRect(
				width() - padding.right() - menu - sideWidth,
				0,
				sideWidth,
				height()),
			_side,
			style::al_center);
	}
}

// A song of the fresh wave: a big cover that lifts under the cursor and
// shows a play button, with the name and the artist under it.
class ChartCard final : public Ui::RippleButton {
public:
	ChartCard(QWidget *parent, QueueTrack track);

	void refreshState();

protected:
	void paintEvent(QPaintEvent *e) override;
	void onStateChanged(State was, StateChangeSource source) override;
	QImage prepareRippleMask() const override;

private:
	[[nodiscard]] QRect coverRect() const;

	QueueTrack _track;
	Artwork _artwork;
	Ui::Animations::Simple _over;
	Ui::Animations::Basic _equalizer;
	PlayState _state;
	bool _wasOver = false;
	bool _new = false;

};

ChartCard::ChartCard(QWidget *parent, QueueTrack track)
: RippleButton(parent, st::hoursgramPlaylistRipple)
, _track(std::move(track))
, _artwork([=] { update(); })
, _new(IsNew(_track.chart)) {
	_equalizer.init([=] { update(); });
	_artwork.setTrack(_track);
	refreshState();
}

void ChartCard::refreshState() {
	const auto state = ComputeState(_track);
	if (_state == state) {
		return;
	}
	_state = state;
	if (_state.playing || _state.loading) {
		if (!_equalizer.animating()) {
			_equalizer.start();
		}
	} else {
		_equalizer.stop();
	}
	update();
}

void ChartCard::onStateChanged(State was, StateChangeSource source) {
	RippleButton::onStateChanged(was, source);
	const auto over = isOver();
	if (_wasOver != over) {
		_wasOver = over;
		_over.start(
			[=] { update(); },
			over ? 0. : 1.,
			over ? 1. : 0.,
			kHoverDuration,
			anim::easeOutCubic);
	}
}

QRect ChartCard::coverRect() const {
	return QRect(0, 0, width(), width());
}

QImage ChartCard::prepareRippleMask() const {
	return Ui::RippleAnimation::RoundRectMask(
		coverRect().size(),
		st::hoursgramMusicCardRadius2);
}

void ChartCard::paintEvent(QPaintEvent *e) {
	auto p = Painter(this);
	const auto over = _over.value(isOver() ? 1. : 0.);
	const auto radius = st::hoursgramMusicCardRadius2;
	const auto lift = int(base::SafeRound(over * st::hoursgramMusicGap / 2.));
	const auto cover = coverRect().translated(0, -lift);

	if (over > 0.) {
		auto hq = PainterHighQualityEnabler(p);
		auto shadow = st::windowShadowFg->c;
		shadow.setAlphaF(0.35 * over);
		p.setPen(Qt::NoPen);
		p.setBrush(shadow);
		p.drawRoundedRect(
			cover.translated(0, st::hoursgramMusicGap),
			radius,
			radius);
	}
	_artwork.paint(
		p,
		cover,
		radius,
		st::hoursgramPlayerCoverIcon,
		st::windowBgRipple->c);
	p.save();
	p.translate(0, -lift);
	paintRipple(p, 0, 0);
	p.restore();

	auto hq = PainterHighQualityEnabler(p);
	if (_new) {
		const auto text = Tr("NEW", "НОВОЕ");
		const auto &font = st::hoursgramMusicCardBadge;
		const auto skip = st::hoursgramMusicRowEqSkip * 4;
		const auto badge = QRect(
			cover.x() + skip * 2,
			cover.y() + skip * 2,
			font->width(text) + skip * 4,
			font->height + skip * 2);
		p.setPen(Qt::NoPen);
		p.setBrush(AccentColor());
		p.drawRoundedRect(badge, badge.height() / 2., badge.height() / 2.);
		p.setPen(st::activeButtonFg);
		p.setFont(font);
		p.drawText(badge, text, style::al_center);
	}

	const auto showPlay = std::max(over, _state.current ? 1. : 0.);
	if (showPlay > 0.) {
		const auto size = st::hoursgramMusicCardPlaySize;
		const auto skip = st::hoursgramMusicGap;
		const auto scale = 0.7 + 0.3 * showPlay;
		const auto center = QPointF(
			cover.x() + cover.width() - skip - size / 2.,
			cover.y() + cover.height() - skip - size / 2.);
		p.save();
		p.setOpacity(p.opacity() * showPlay);
		p.translate(center);
		p.scale(scale, scale);
		p.setPen(Qt::NoPen);
		p.setBrush(AccentColor());
		p.drawEllipse(QRectF(-size / 2., -size / 2., size, size));
		if (_state.current && (_state.playing || _state.loading)) {
			PaintEqualizer(
				p,
				QRect(-size / 2, -size / 2, size, size),
				st::activeButtonFg->c,
				true);
		} else {
			const auto &icon = st::hoursgramMusicCardPlayIcon;
			icon.paint(
				p,
				-icon.width() / 2 + st::hoursgramMusicRowEqSkip,
				-icon.height() / 2,
				size);
		}
		p.restore();
	}

	const auto textTop = coverRect().height() + st::hoursgramMusicGap;
	p.setPen(_state.current ? st::windowActiveTextFg : st::windowBoldFg);
	p.setFont(st::hoursgramMusicCardTitle);
	p.drawTextLeft(
		0,
		textTop,
		width(),
		st::hoursgramMusicCardTitle->elided(_track.chart.title, width()));
	p.setPen(st::windowSubTextFg);
	p.setFont(st::hoursgramMusicCardSub);
	p.drawTextLeft(
		0,
		textTop
			+ st::hoursgramMusicCardTitle->height
			+ st::hoursgramMusicRowLinesSkip,
		width(),
		st::hoursgramMusicCardSub->elided(_track.chart.artist, width()));
}

// Lays the cards out in as many columns as fit, stretching them a little
// so that the right edge of the last column lines up with the page.
class CardsGrid final : public Ui::RpWidget {
public:
	using RpWidget::RpWidget;

	void add(not_null<ChartCard*> card) {
		_cards.push_back(card);
	}
	[[nodiscard]] const std::vector<not_null<ChartCard*>> &cards() const {
		return _cards;
	}

protected:
	int resizeGetHeight(int newWidth) override {
		const auto skip = st::hoursgramMusicCardSkip;
		const auto wanted = st::hoursgramMusicCardWidth;
		const auto columns = std::max((newWidth + skip) / (wanted + skip), 1);
		const auto cardWidth = std::max(
			(newWidth - (columns - 1) * skip) / columns,
			1);
		const auto textHeight = st::hoursgramMusicGap
			+ st::hoursgramMusicCardTitle->height
			+ st::hoursgramMusicRowLinesSkip
			+ st::hoursgramMusicCardSub->height
			+ st::hoursgramMusicGap;
		const auto cardHeight = cardWidth + textHeight;
		auto index = 0;
		for (const auto &card : _cards) {
			const auto row = index / columns;
			const auto column = index % columns;
			card->setGeometry(
				column * (cardWidth + skip),
				row * (cardHeight + skip),
				cardWidth,
				cardHeight);
			++index;
		}
		const auto rows = (int(_cards.size()) + columns - 1) / columns;
		return rows ? (rows * cardHeight + (rows - 1) * skip) : 0;
	}

private:
	std::vector<not_null<ChartCard*>> _cards;

};

[[nodiscard]] QString AlbumTypeText(const QString &type) {
	if (type == u"single"_q) {
		return Tr("Single", "Сингл");
	} else if (type == u"ep"_q) {
		return u"EP"_q;
	} else if (type == u"compile"_q) {
		return Tr("Compilation", "Сборник");
	}
	return Tr("Album", "Альбом");
}

[[nodiscard]] QString AlbumSubtitle(const Album &album) {
	auto parts = QStringList();
	if (album.released.isValid()) {
		parts.push_back(QString::number(album.released.year()));
	}
	parts.push_back(AlbumTypeText(album.type));
	return parts.join(u" \xC2\xB7 "_q);
}

[[nodiscard]] QueueTrack AlbumCoverTrack(const Album &album) {
	return FromChart(ChartTrack{
		.title = album.title,
		.artist = album.artist,
		.artworkUrl = album.artworkUrl,
	});
}

// Loads the songs of the album and plays them in their order.
void PlayAlbum(
		not_null<Main::Session*> session,
		std::shared_ptr<Ui::Show> show,
		const Album &album) {
	show->showToast(Tr("Opening the album...", "Открываю альбом..."));
	const auto weak = base::make_weak(session);
	LoadAlbum(album, [=](AlbumDetails details) {
		const auto strong = weak.get();
		if (!strong) {
			return;
		} else if (details.failed) {
			show->showToast(Tr(
				"Could not load the songs of the album.",
				"Не удалось загрузить треки альбома."));
			return;
		}
		auto tracks = std::vector<QueueTrack>();
		tracks.reserve(details.tracks.size());
		for (const auto &track : details.tracks) {
			tracks.push_back(FromChart(track));
		}
		Queue::Instance().start(strong, std::move(tracks), 0);
	});
}

// A release as a big cover with its name under it. The round button on the
// cover plays it, the rest of the card opens it.
class AlbumCard final : public Ui::RippleButton {
public:
	AlbumCard(QWidget *parent, Album album);

	[[nodiscard]] const Album &album() const {
		return _album;
	}
	[[nodiscard]] bool isPlayAt(QPoint point) const;

protected:
	void paintEvent(QPaintEvent *e) override;
	void onStateChanged(State was, StateChangeSource source) override;
	QImage prepareRippleMask() const override;

private:
	[[nodiscard]] QRect coverRect() const;
	[[nodiscard]] QRect playRect() const;

	Album _album;
	Artwork _artwork;
	Ui::Animations::Simple _over;
	bool _wasOver = false;

};

AlbumCard::AlbumCard(QWidget *parent, Album album)
: RippleButton(parent, st::hoursgramPlaylistRipple)
, _album(std::move(album))
, _artwork([=] { update(); }) {
	_artwork.setTrack(AlbumCoverTrack(_album));
}

QRect AlbumCard::coverRect() const {
	return QRect(0, 0, width(), width());
}

QRect AlbumCard::playRect() const {
	const auto size = st::hoursgramMusicCardPlaySize;
	const auto skip = st::hoursgramMusicGap;
	const auto cover = coverRect();
	return QRect(
		cover.x() + cover.width() - skip - size,
		cover.y() + cover.height() - skip - size,
		size,
		size);
}

bool AlbumCard::isPlayAt(QPoint point) const {
	const auto skip = st::hoursgramMusicGap / 2;
	return playRect().marginsAdded({ skip, skip, skip, skip }).contains(point);
}

void AlbumCard::onStateChanged(State was, StateChangeSource source) {
	RippleButton::onStateChanged(was, source);
	const auto over = isOver();
	if (_wasOver != over) {
		_wasOver = over;
		_over.start(
			[=] { update(); },
			over ? 0. : 1.,
			over ? 1. : 0.,
			kHoverDuration,
			anim::easeOutCubic);
	}
}

QImage AlbumCard::prepareRippleMask() const {
	return Ui::RippleAnimation::RoundRectMask(
		coverRect().size(),
		st::hoursgramMusicCardRadius2);
}

void AlbumCard::paintEvent(QPaintEvent *e) {
	auto p = Painter(this);
	const auto over = _over.value(isOver() ? 1. : 0.);
	const auto radius = st::hoursgramMusicCardRadius2;
	const auto lift = int(base::SafeRound(over * st::hoursgramMusicGap / 2.));
	const auto cover = coverRect().translated(0, -lift);

	if (over > 0.) {
		auto hq = PainterHighQualityEnabler(p);
		auto shadow = st::windowShadowFg->c;
		shadow.setAlphaF(0.35 * over);
		p.setPen(Qt::NoPen);
		p.setBrush(shadow);
		p.drawRoundedRect(
			cover.translated(0, st::hoursgramMusicGap),
			radius,
			radius);
	}
	_artwork.paint(
		p,
		cover,
		radius,
		st::hoursgramPlayerCoverIcon,
		st::windowBgRipple->c);
	p.save();
	p.translate(0, -lift);
	paintRipple(p, 0, 0);
	p.restore();

	{
		auto hq = PainterHighQualityEnabler(p);
		const auto play = playRect().translated(0, -lift);
		const auto scale = 0.9 + 0.1 * over;
		const auto size = st::hoursgramMusicCardPlaySize;
		p.save();
		p.translate(QPointF(play.center()) + QPointF(0.5, 0.5));
		p.scale(scale, scale);
		p.setPen(Qt::NoPen);
		p.setBrush(AccentColor());
		p.drawEllipse(QRectF(-size / 2., -size / 2., size, size));
		const auto &icon = st::hoursgramMusicCardPlayIcon;
		icon.paint(
			p,
			-icon.width() / 2 + st::hoursgramMusicRowEqSkip,
			-icon.height() / 2,
			size);
		p.restore();
	}

	const auto textTop = coverRect().height() + st::hoursgramMusicGap;
	p.setPen(st::windowBoldFg);
	p.setFont(st::hoursgramMusicCardTitle);
	p.drawTextLeft(
		0,
		textTop,
		width(),
		st::hoursgramMusicCardTitle->elided(_album.title, width()));
	p.setPen(st::windowSubTextFg);
	p.setFont(st::hoursgramMusicCardSub);
	p.drawTextLeft(
		0,
		textTop
			+ st::hoursgramMusicCardTitle->height
			+ st::hoursgramMusicRowLinesSkip,
		width(),
		st::hoursgramMusicCardSub->elided(AlbumSubtitle(_album), width()));
}

// The album cards in as many columns as fit, like the cards of songs.
class AlbumsGrid final : public Ui::RpWidget {
public:
	using RpWidget::RpWidget;

	void add(not_null<AlbumCard*> card) {
		_cards.push_back(card);
	}

protected:
	int resizeGetHeight(int newWidth) override {
		const auto skip = st::hoursgramMusicCardSkip;
		const auto wanted = st::hoursgramMusicCardWidth;
		const auto columns = std::max((newWidth + skip) / (wanted + skip), 1);
		const auto cardWidth = std::max(
			(newWidth - (columns - 1) * skip) / columns,
			1);
		const auto textHeight = st::hoursgramMusicGap
			+ st::hoursgramMusicCardTitle->height
			+ st::hoursgramMusicRowLinesSkip
			+ st::hoursgramMusicCardSub->height
			+ st::hoursgramMusicGap;
		const auto cardHeight = cardWidth + textHeight;
		auto index = 0;
		for (const auto &card : _cards) {
			const auto row = index / columns;
			const auto column = index % columns;
			card->setGeometry(
				column * (cardWidth + skip),
				row * (cardHeight + skip),
				cardWidth,
				cardHeight);
			++index;
		}
		const auto rows = (int(_cards.size()) + columns - 1) / columns;
		return rows ? (rows * cardHeight + (rows - 1) * skip) : 0;
	}

private:
	std::vector<not_null<AlbumCard*>> _cards;

};

// The top of the page of an album: the big cover on the left, what the
// catalog says of the release on the right and the buttons under it.
class AlbumHeader final : public Ui::RpWidget {
public:
	AlbumHeader(QWidget *parent, Album album)
	: RpWidget(parent)
	, _album(std::move(album))
	, _artwork([=] { update(); })
	, _play(Ui::CreateChild<Ui::RoundButton>(
		this,
		rpl::single(Tr("Listen", "Слушать")),
		st::hoursgramMusicAction))
	, _shuffle(Ui::CreateChild<Ui::RoundButton>(
		this,
		rpl::single(Tr("Shuffle", "Перемешать")),
		st::hoursgramMusicActionSecondary)) {
		_artwork.setTrack(AlbumCoverTrack(_album));
		TintButton(_play, true);
		TintButton(_shuffle, false);
		_play->show();
		_shuffle->show();
		resize(width(), st::hoursgramMusicNowCover);
	}

	void setDetails(const AlbumDetails &details) {
		const auto artwork = _album.artworkUrl;
		_album = details.album;
		if (_album.artworkUrl.isEmpty()) {
			_album.artworkUrl = artwork;
		}
		_count = int(details.tracks.size());
		_duration = details.duration;
		update();
	}

	[[nodiscard]] not_null<Ui::RoundButton*> play() const {
		return _play;
	}
	[[nodiscard]] not_null<Ui::RoundButton*> shuffle() const {
		return _shuffle;
	}

protected:
	int resizeGetHeight(int newWidth) override {
		_cover = std::min(st::hoursgramMusicNowCover, std::max(newWidth / 3, 1));
		const auto left = _cover + st::hoursgramMusicSectionSkip;
		const auto buttonsTop = _cover - _play->height();
		_play->moveToLeft(left, buttonsTop, newWidth);
		_shuffle->moveToLeft(
			left + _play->width() + st::hoursgramMusicActionSkip,
			buttonsTop,
			newWidth);
		return _cover;
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = Painter(this);
		_artwork.paint(
			p,
			QRect(0, 0, _cover, _cover),
			st::hoursgramMusicNowCoverRadius,
			st::hoursgramPlayerCoverIcon,
			st::windowBgRipple->c);

		const auto left = _cover + st::hoursgramMusicSectionSkip;
		const auto available = std::max(width() - left, 1);
		auto top = 0;
		const auto line = [&](
				const style::font &font,
				const style::color &color,
				const QString &text) {
			if (text.isEmpty()) {
				return;
			}
			p.setFont(font);
			p.setPen(color);
			p.drawTextLeft(left, top, width(), font->elided(text, available));
			top += font->height + st::hoursgramMusicRowLinesSkip;
		};
		line(
			st::hoursgramMusicCardSub,
			st::windowSubTextFg,
			AlbumTypeText(_album.type).toUpper());
		line(st::hoursgramMusicPageTitle, st::windowBoldFg, _album.title);
		line(st::hoursgramMusicCardTitle, st::windowFg, _album.artist);
		top += st::hoursgramMusicGap;

		auto meta = QStringList();
		if (_album.released.isValid()) {
			meta.push_back(FormatReleased(_album.released)
				+ ' '
				+ QString::number(_album.released.year()));
		}
		const auto count = _count ? _count : _album.trackCount;
		if (count) {
			meta.push_back(Tr("%1 tracks", "треков: %1").arg(count));
		}
		if (_duration > 0) {
			const auto minutes = int((_duration + 30'000) / 60'000);
			meta.push_back(Tr("%1 min", "%1 мин").arg(minutes));
		}
		if (_album.explicitContent) {
			meta.push_back(u"18+"_q);
		}
		line(
			st::hoursgramMusicPageAbout,
			st::windowSubTextFg,
			meta.join(u" \xC2\xB7 "_q));
		line(st::hoursgramMusicPageAbout, st::windowSubTextFg, _album.genre);
		line(st::hoursgramMusicCardSub, st::windowSubTextFg, _album.label);
	}

private:
	Album _album;
	Artwork _artwork;
	not_null<Ui::RoundButton*> _play;
	not_null<Ui::RoundButton*> _shuffle;
	int _cover = 0;
	int _count = 0;
	crl::time _duration = 0;

};

// Grey shapes in the place of the rows while something loads, softly
// pulsing so that the wait reads as progress.
class Skeleton final : public Ui::RpWidget {
public:
	Skeleton(QWidget *parent, int rows)
	: RpWidget(parent)
	, _rows(rows) {
		_animation.init([=] { update(); });
		_animation.start();
		resize(width(), _rows * st::hoursgramMusicRowHeight);
	}

protected:
	int resizeGetHeight(int newWidth) override {
		return _rows * st::hoursgramMusicRowHeight;
	}
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		p.setPen(Qt::NoPen);
		const auto padding = st::hoursgramMusicRowPadding;
		const auto cover = st::hoursgramMusicRowCover;
		const auto left = padding.left() + st::hoursgramMusicRowIndexWidth;
		const auto textLeft = left + cover + st::hoursgramMusicRowCoverSkip;
		const auto line = st::hoursgramMusicRowTitle->height / 2;
		const auto now = crl::now();
		for (auto i = 0; i != _rows; ++i) {
			const auto top = i * st::hoursgramMusicRowHeight;
			const auto phase = 0.5 + 0.5 * std::sin(now / 260. - i * 0.6);
			auto color = st::windowBgOver->c;
			color.setAlphaF(color.alphaF() * (0.45 + 0.55 * phase));
			p.setBrush(color);
			p.drawRoundedRect(
				QRect(
					left,
					top + (st::hoursgramMusicRowHeight - cover) / 2,
					cover,
					cover),
				st::hoursgramMusicRowCoverRadius,
				st::hoursgramMusicRowCoverRadius);
			const auto widthTitle = std::max(width() / 3 - i * 7, line * 4);
			const auto widthSub = std::max(width() / 5 + i * 5, line * 3);
			p.drawRoundedRect(
				QRect(
					textLeft,
					top + st::hoursgramMusicRowTitleTop + line / 2,
					widthTitle,
					line),
				line / 2.,
				line / 2.);
			p.drawRoundedRect(
				QRect(
					textLeft,
					top + st::hoursgramMusicRowSubTop + line / 2,
					widthSub,
					line),
				line / 2.,
				line / 2.);
		}
	}

private:
	int _rows = 0;
	Ui::Animations::Basic _animation;

};

// A page title with a quieter line under it.
class PageHeader final : public Ui::RpWidget {
public:
	PageHeader(QWidget *parent, QString title, QString about, bool big)
	: RpWidget(parent)
	, _title(std::move(title))
	, _about(std::move(about))
	, _big(big) {
		resize(width(), computeHeight());
	}

	void setTexts(QString title, QString about) {
		_title = std::move(title);
		_about = std::move(about);
		resizeToWidth(width());
		update();
	}

protected:
	int resizeGetHeight(int newWidth) override {
		return computeHeight();
	}
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		const auto &font = _big
			? st::hoursgramMusicPageTitle
			: st::hoursgramMusicSectionTitle;
		p.setPen(st::windowBoldFg);
		p.setFont(font);
		p.drawText(0, font->ascent, font->elided(_title, width()));
		if (!_about.isEmpty()) {
			p.setPen(st::windowSubTextFg);
			p.setFont(st::hoursgramMusicPageAbout);
			p.drawText(
				0,
				font->height
					+ st::hoursgramMusicPageAboutSkip
					+ st::hoursgramMusicPageAbout->ascent,
				st::hoursgramMusicPageAbout->elided(_about, width()));
		}
	}

private:
	[[nodiscard]] int computeHeight() const {
		const auto &font = _big
			? st::hoursgramMusicPageTitle
			: st::hoursgramMusicSectionTitle;
		return font->height + (_about.isEmpty()
			? 0
			: (st::hoursgramMusicPageAboutSkip
				+ st::hoursgramMusicPageAbout->height));
	}

	QString _title;
	QString _about;
	bool _big = false;

};

// The banner on top of the home page: the accent fading into the card
// color, with the covers of the newest songs fanned out on the right. They
// spread a little further under the cursor.
class HeroBanner final : public Ui::RpWidget {
public:
	HeroBanner(QWidget *parent, std::vector<ChartTrack> covers);

	[[nodiscard]] rpl::producer<> playRequests() const {
		return _playRequests.events();
	}

protected:
	void paintEvent(QPaintEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;
	void enterEventHook(QEnterEvent *e) override;
	void leaveEventHook(QEvent *e) override;

private:
	std::vector<std::unique_ptr<Artwork>> _covers;
	object_ptr<Ui::RoundButton> _play;
	Ui::Animations::Simple _spread;
	Ui::Animations::Simple _shown;
	rpl::event_stream<> _playRequests;
	bool _over = false;

};

HeroBanner::HeroBanner(QWidget *parent, std::vector<ChartTrack> covers)
: RpWidget(parent)
, _play(
	this,
	rpl::single(Tr("Play the wave", "Слушать волну")),
	st::hoursgramMusicActionSecondary) {
	resize(width(), st::hoursgramMusicHeroHeight);
	TintButton(_play.data(), false);
	for (const auto &track : covers) {
		if (int(_covers.size()) >= kHeroCovers) {
			break;
		}
		auto artwork = std::make_unique<Artwork>([=] { update(); });
		artwork->setTrack(FromChart(track));
		_covers.push_back(std::move(artwork));
	}
	_play->setClickedCallback([=] {
		_playRequests.fire({});
	});
	_play->show();
	_shown.start(
		[=] { update(); },
		0.,
		1.,
		kCoverDuration * 2,
		anim::easeOutCubic);
}

void HeroBanner::resizeEvent(QResizeEvent *e) {
	const auto padding = st::hoursgramMusicHeroPadding;
	_play->moveToLeft(
		padding.left(),
		height() - padding.bottom() - _play->height(),
		width());
}

void HeroBanner::enterEventHook(QEnterEvent *e) {
	_over = true;
	_spread.start(
		[=] { update(); },
		0.,
		1.,
		kCoverDuration,
		anim::easeOutCubic);
}

void HeroBanner::leaveEventHook(QEvent *e) {
	_over = false;
	_spread.start(
		[=] { update(); },
		1.,
		0.,
		kCoverDuration,
		anim::easeOutCubic);
}

void HeroBanner::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	auto hq = PainterHighQualityEnabler(p);
	const auto radius = st::hoursgramMusicHeroRadius;
	auto gradient = QLinearGradient(0, 0, width(), height());
	const auto accent = AccentColor();
	gradient.setColorAt(0., accent);
	gradient.setColorAt(1., anim::color(accent, CardColor(), 0.85));
	p.setPen(Qt::NoPen);
	p.setBrush(gradient);
	p.drawRoundedRect(rect(), radius, radius);

	const auto padding = st::hoursgramMusicHeroPadding;
	const auto size = st::hoursgramMusicHeroCoverSize;
	const auto count = int(_covers.size());
	const auto fanWidth = count
		? int(size + (count - 1) * st::hoursgramMusicHeroCoverShift * 1.1)
		: 0;
	const auto fanFits = count
		&& (width() - padding.left() - padding.right() - fanWidth
			>= st::hoursgramMusicCardWidth * 2);
	const auto textWidth = std::max(
		width()
			- padding.left()
			- padding.right()
			- (fanFits ? (fanWidth + st::hoursgramMusicSectionSkip) : 0),
		0);
	const auto &titleFont = st::hoursgramMusicHeroTitle;
	const auto &aboutFont = st::hoursgramMusicHeroAbout;
	p.setPen(st::activeButtonFg);
	p.setFont(titleFont);
	p.drawText(
		padding.left(),
		padding.top() + titleFont->ascent,
		titleFont->elided(Tr("Fresh wave", "Свежая волна"), textWidth));
	p.setFont(aboutFont);
	p.setOpacity(0.8);
	p.drawText(
		padding.left(),
		padding.top()
			+ titleFont->height
			+ st::hoursgramMusicPageAboutSkip
			+ aboutFont->ascent,
		aboutFont->elided(
			Tr(
				"New songs that everybody listens to right now",
				"Новинки, которые слушают прямо сейчас"),
			textWidth));
	p.setOpacity(1.);
	if (!fanFits) {
		return;
	}

	const auto shown = _shown.value(1.);
	const auto spread = _spread.value(_over ? 1. : 0.);
	const auto shift = st::hoursgramMusicHeroCoverShift
		* (0.85 + 0.25 * spread);
	const auto right = width() - padding.right();
	const auto top = (height() - size) / 2;
	for (auto i = count; i != 0;) {
		--i;
		const auto progress = std::clamp(shown * count - i, 0., 1.);
		if (progress <= 0.) {
			continue;
		}
		const auto x = right - size - (count - 1 - i) * shift;
		const auto angle = (i - (count - 1) / 2.) * 4. * (0.5 + spread);
		p.save();
		p.setOpacity(progress);
		p.translate(x + size / 2., top + size / 2. + (1. - progress) * 20.);
		p.rotate(angle);
		_covers[i]->paint(
			p,
			QRect(-size / 2, -size / 2, size, size),
			st::hoursgramMusicCardRadius2,
			st::hoursgramPlayerCoverIcon,
			st::windowBgRipple->c);
		p.restore();
	}
}

// The lyrics of the track in play, one line under another. The line the
// playback is inside of is highlighted and kept in the middle; a click on
// a timed line seeks to it, and scrolling by hand holds the view for a few
// seconds before it follows the playback again.
class LyricsView final : public Ui::RpWidget {
public:
	explicit LyricsView(QWidget *parent);

	void setLyrics(Lyrics lyrics);
	void setPlaceholder(const QString &text);
	void setPosition(crl::time position);
	void setSeekCallback(Fn<void(crl::time)> callback);
	// Lyrics without timings are spread over the song by this.
	void setDuration(crl::time duration);

	[[nodiscard]] const Lyrics &lyrics() const {
		return _source;
	}

protected:
	void paintEvent(QPaintEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;
	void wheelEvent(QWheelEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;

private:
	struct Line {
		QString text;
		QString translation;
		crl::time at = -1;
		int index = 0;
		int top = 0;
		int height = 0;
		int textHeight = 0;
		int translationHeight = 0;
		bool singleLine = true;
		bool background = false;
	};

	[[nodiscard]] QFont lineFont() const;
	[[nodiscard]] QFont translationFont() const;
	[[nodiscard]] int lineAlignFlag() const;
	void relayout();
	void validateLayout();
	void estimateTimings();
	void setActive(int index);
	void scrollTo(int top, bool animated);
	[[nodiscard]] int currentScrollTop() const;
	[[nodiscard]] int maxScrollTop() const;
	[[nodiscard]] int lineAt(QPoint point);

	std::vector<Line> _lines;
	Lyrics _source;
	crl::time _position = 0;
	crl::time _duration = 0;
	QString _placeholder;
	Ui::Animations::Simple _scroll;
	Ui::Animations::Simple _activeChange;
	Fn<void(crl::time)> _seek;
	crl::time _manualUntil = 0;
	QSize _layoutSize;
	int _layoutFontSize = 0;
	int _layoutLineGap = 0;
	bool _layoutCentered = false;
	int _contentHeight = 0;
	int _scrollTop = 0;
	int _active = -1;
	int _previous = -1;

};

LyricsView::LyricsView(QWidget *parent) : RpWidget(parent) {
	setMouseTracking(true);
	PlayerCustomization::Instance().changes(
	) | rpl::on_next([=] {
		_layoutSize = QSize();
		relayout();
		update();
	}, lifetime());
}

QFont LyricsView::lineFont() const {
	auto font = st::hoursgramMusicLyricsActive.font->f;
	const auto px = PlayerCustomization::Instance().settings().lyricsFontSize;
	font.setPixelSize(style::ConvertScale(std::clamp(px, 16, 30)));
	font.setWeight(QFont::DemiBold);
	return font;
}

QFont LyricsView::translationFont() const {
	auto font = st::hoursgramMusicLyricsTranslation.font->f;
	const auto px = std::max(
		12,
		PlayerCustomization::Instance().settings().lyricsFontSize - 6);
	font.setPixelSize(style::ConvertScale(px));
	return font;
}

int LyricsView::lineAlignFlag() const {
	return PlayerCustomization::Instance().settings().lyricsCentered
		? Qt::AlignHCenter
		: Qt::AlignLeft;
}

void LyricsView::setPlaceholder(const QString &text) {
	_placeholder = text;
	update();
}

void LyricsView::setSeekCallback(Fn<void(crl::time)> callback) {
	_seek = std::move(callback);
}

void LyricsView::setLyrics(Lyrics lyrics) {
	_lines.clear();
	_lines.reserve(lyrics.lines.size());
	auto index = 0;
	for (const auto &line : lyrics.lines) {
		auto entry = Line();
		entry.at = line.at;
		entry.index = index++;
		entry.background = line.background();
		entry.text = line.text;
		entry.translation = line.translation;
		_lines.push_back(std::move(entry));
	}
	_source = std::move(lyrics);
	_active = _previous = -1;
	_scroll.stop();
	_scrollTop = 0;
	_manualUntil = 0;
	_layoutSize = QSize();
	estimateTimings();
	relayout();
	update();
}

void LyricsView::setDuration(crl::time duration) {
	if (_duration == duration) {
		return;
	}
	_duration = duration;
	estimateTimings();
}

// Plain lyrics carry no timings, so they would stand still. They are spread
// over the song instead: after a short intro and before the end, every line
// takes the time its length asks for, an empty line between verses a little.
// It is a guess, but the lines move along with the song.
void LyricsView::estimateTimings() {
	if (_source.synced() || _duration <= 0 || _lines.empty()) {
		return;
	}
	const auto intro = std::min(_duration / 10, crl::time(15'000));
	const auto outro = std::min(_duration / 20, crl::time(10'000));
	const auto span = _duration - intro - outro;
	if (span <= 0) {
		return;
	}
	auto weights = std::vector<int>();
	weights.reserve(_lines.size());
	auto total = 0;
	for (const auto &line : _lines) {
		const auto &text = _source.lines[line.index].text;
		const auto weight = text.trimmed().isEmpty()
			? 6
			: std::max(int(text.size()), 12);
		weights.push_back(weight);
		total += weight;
	}
	auto passed = 0;
	for (auto i = 0, count = int(_lines.size()); i != count; ++i) {
		_lines[i].at = intro + span * passed / total;
		passed += weights[i];
	}
	setPosition(_position);
}

void LyricsView::resizeEvent(QResizeEvent *e) {
	relayout();
}

// Line tops and heights are measured with exact QFontMetrics word-wrap
// bounding boxes (with safety padding) so wrapped lines can never overlap.
void LyricsView::validateLayout() {
	const auto s = PlayerCustomization::Instance().settings();
	if (_layoutSize != size()
		|| _layoutFontSize != s.lyricsFontSize
		|| _layoutLineGap != s.lyricsLineGap
		|| _layoutCentered != s.lyricsCentered) {
		relayout();
	}
}

void LyricsView::relayout() {
	const auto padding = st::hoursgramMusicLyricsPadding;
	const auto inner = width() - padding.left() - padding.right();
	const auto available = std::min(inner, 640);
	if (available <= 0) {
		_layoutSize = QSize();
		return;
	}
	const auto s = PlayerCustomization::Instance().settings();
	_layoutSize = size();
	_layoutFontSize = s.lyricsFontSize;
	_layoutLineGap = s.lyricsLineGap;
	_layoutCentered = s.lyricsCentered;

	const auto font = lineFont();
	const auto fm = QFontMetrics(font, this);
	const auto transFont = translationFont();
	const auto tfm = QFontMetrics(transFont, this);
	const auto wrapFlags = lineAlignFlag()
		| Qt::AlignTop
		| Qt::TextWordWrap
		| Qt::TextWrapAnywhere;
	const auto lineGap = style::ConvertScale(std::clamp(s.lyricsLineGap, 10, 36));
	const auto transSkip = st::hoursgramMusicLyricsTranslationSkip + 2;

	auto top = std::max(padding.top(), height() / 3);
	for (auto &line : _lines) {
		line.top = top;
		if (line.text.trimmed().isEmpty()) {
			line.textHeight = std::max(14, fm.height() / 2);
			line.singleLine = true;
		} else {
			const auto br = fm.boundingRect(
				QRect(0, 0, available, 1000000),
				wrapFlags,
				line.text);
			line.textHeight = std::max(fm.height(), br.height()) + 8;
			line.singleLine = (br.height() <= fm.height() + fm.leading() + 4);
		}
		line.height = line.textHeight;
		line.translationHeight = 0;
		if (!line.translation.trimmed().isEmpty()) {
			const auto tbr = tfm.boundingRect(
				QRect(0, 0, available, 1000000),
				wrapFlags,
				line.translation);
			line.translationHeight = std::max(tfm.height(), tbr.height()) + 6;
			line.height += transSkip + line.translationHeight;
		}
		top += line.height + lineGap;
	}
	_contentHeight = top + std::max(padding.bottom(), height() / 2);

	// Keep the line in play in the middle after the lines were rewrapped,
	// unless the view is held by hand.
	if (_active >= 0
		&& _active < int(_lines.size())
		&& crl::now() >= _manualUntil) {
		const auto &line = _lines[_active];
		_scroll.stop();
		_scrollTop = line.top + line.height / 2 - height() / 2;
	}
	_scrollTop = std::clamp(_scrollTop, 0, maxScrollTop());
}

void LyricsView::setPosition(crl::time position) {
	_position = position;
	if (_active >= 0
		&& _active < int(_lines.size())
		&& !_source.lines[_lines[_active].index].words.empty()) {
		// The words fill as they are sung.
		update();
	}
	auto index = -1;
	for (auto i = 0, count = int(_lines.size()); i != count; ++i) {
		if (_lines[i].at >= 0 && _lines[i].at <= position) {
			index = i;
		} else if (_lines[i].at > position) {
			break;
		}
	}
	setActive(index);
}

void LyricsView::setActive(int index) {
	if (_active == index) {
		return;
	}
	validateLayout();
	_previous = _active;
	_active = index;
	_activeChange.stop();
	_activeChange.start([=] { update(); }, 0., 1., kLyricsScrollDuration);
	if (_active >= 0
		&& _active < int(_lines.size())
		&& crl::now() >= _manualUntil) {
		const auto &line = _lines[_active];
		scrollTo(line.top + line.height / 2 - height() / 2, true);
	}
	update();
}

int LyricsView::currentScrollTop() const {
	return int(base::SafeRound(_scroll.value(_scrollTop)));
}

int LyricsView::maxScrollTop() const {
	return std::max(_contentHeight - height(), 0);
}

void LyricsView::scrollTo(int top, bool animated) {
	const auto clamped = std::clamp(top, 0, maxScrollTop());
	if (clamped == _scrollTop && !_scroll.animating()) {
		return;
	}
	const auto from = currentScrollTop();
	_scrollTop = clamped;
	_scroll.stop();
	if (animated) {
		_scroll.start(
			[=] { update(); },
			from,
			clamped,
			kLyricsScrollDuration,
			anim::easeOutCubic);
	}
	update();
}

void LyricsView::wheelEvent(QWheelEvent *e) {
	if (_lines.empty()) {
		return;
	}
	validateLayout();
	_manualUntil = crl::now() + kLyricsManualPause;
	scrollTo(currentScrollTop() - e->angleDelta().y() / 2, false);
	e->accept();
}

int LyricsView::lineAt(QPoint point) {
	validateLayout();
	const auto y = point.y() + currentScrollTop();
	for (auto i = 0, count = int(_lines.size()); i != count; ++i) {
		const auto &line = _lines[i];
		if (y >= line.top && y < line.top + line.height) {
			return (line.at >= 0) ? i : -1;
		}
	}
	return -1;
}

void LyricsView::mouseMoveEvent(QMouseEvent *e) {
	setCursor((_seek && lineAt(e->pos()) >= 0)
		? style::cur_pointer
		: style::cur_default);
}

void LyricsView::mousePressEvent(QMouseEvent *e) {
	const auto index = lineAt(e->pos());
	if (index >= 0 && _seek) {
		_manualUntil = 0;
		_seek(_lines[index].at);
	}
}

void LyricsView::paintEvent(QPaintEvent *e) {
	auto p = Painter(this);
	const auto padding = st::hoursgramMusicLyricsPadding;
	const auto inner = width() - padding.left() - padding.right();
	const auto available = std::min(inner, 640);
	if (available <= 0) {
		return;
	}
	const auto textLeft = padding.left() + std::max((inner - available) / 2, 0);
	const auto alignFlag = lineAlignFlag();
	const auto wrapFlags = alignFlag
		| Qt::AlignTop
		| Qt::TextWordWrap
		| Qt::TextWrapAnywhere;
	if (_lines.empty()) {
		p.setFont(st::hoursgramLyricsInactive.font);
		p.setPen(st::windowSubTextFg);
		p.drawText(
			QRect(textLeft, 0, available, height()),
			Qt::AlignCenter | Qt::TextWordWrap,
			_placeholder);
		return;
	}
	validateLayout();
	const auto look = PlayerCustomization::Instance().settings();
	const auto useLightOnDark = [&] {
		if (look.bgMode == PlayerBgMode::Media) {
			return true;
		}
		if (look.bgMode == PlayerBgMode::Solid) {
			const auto c = QColor(look.bgColor);
			if (c.isValid()) {
				const auto lum = 0.299 * c.redF() + 0.587 * c.greenF() + 0.114 * c.blueF();
				return lum < 0.5;
			}
		}
		return false;
	}();
	const auto activePenColor = useLightOnDark
		? QColor(255, 255, 255)
		: st::windowBoldFg->c;
	const auto inactivePenColor = useLightOnDark
		? QColor(220, 224, 234)
		: st::windowSubTextFg->c;
	const auto font = lineFont();
	const auto fm = QFontMetrics(font, this);
	const auto transFont = translationFont();
	const auto transSkip = st::hoursgramMusicLyricsTranslationSkip + 2;
	const auto shift = currentScrollTop();
	const auto change = _activeChange.value(1.);
	const auto clip = e->rect();
	const auto bottom = clip.y() + clip.height();
	for (auto i = 0, count = int(_lines.size()); i != count; ++i) {
		const auto &line = _lines[i];
		const auto top = line.top - shift;
		if (top + line.height < clip.y()) {
			continue;
		} else if (top > bottom) {
			break;
		} else if (line.text.trimmed().isEmpty()) {
			continue;
		}
		const auto activeness = (i == _active)
			? change
			: (i == _previous)
			? (1. - change)
			: 0.;
		const auto passed = (_active >= 0 && i < _active);
		const auto background = line.background
			? st::hoursgramMusicLyricsBackgroundOpacity
			: 1.;
		const auto opacity = (0.34 + 0.66 * activeness - (passed ? 0.08 : 0.))
			* background;
		const auto lineRect = QRect(textLeft, top, available, line.textHeight);
		p.setFont(font);
		const auto &source = _source.lines[line.index];
		const auto sung = (i == _active) ? source.sungAt(_position) : -1.;

		p.save();
		p.setClipRect(lineRect, Qt::IntersectClip);
		if (sung >= 0. && line.singleLine) {
			const auto len = std::max(1, int(source.text.size()));
			const auto ratio = std::clamp(sung / float64(len), 0., 1.);
			const auto lineW = std::min(available, fm.horizontalAdvance(line.text));
			const auto lineStartX = (alignFlag == Qt::AlignHCenter)
				? (textLeft + std::max(0, (available - lineW) / 2))
				: textLeft;
			p.setOpacity(0.42 * background);
			p.setPen(inactivePenColor);
			p.drawText(lineRect, wrapFlags, line.text);
			if (ratio > 0.001) {
				p.save();
				const auto clipW = int(std::ceil(lineW * ratio));
				p.setClipRect(
					QRect(lineStartX, top, std::max(0, clipW), line.textHeight),
					Qt::IntersectClip);
				p.setOpacity(background);
				p.setPen(activePenColor);
				p.drawText(lineRect, wrapFlags, line.text);
				p.restore();
			}
		} else {
			p.setOpacity(opacity);
			p.setPen(anim::color(
				inactivePenColor,
				activePenColor,
				activeness));
			p.drawText(lineRect, wrapFlags, line.text);
		}
		p.restore();

		if (!line.translation.trimmed().isEmpty() && line.translationHeight > 0) {
			const auto transRect = QRect(
				textLeft,
				top + line.textHeight + transSkip,
				available,
				line.translationHeight);
			p.save();
			p.setClipRect(transRect, Qt::IntersectClip);
			p.setOpacity(opacity * 0.82);
			p.setFont(transFont);
			p.setPen(inactivePenColor);
			p.drawText(transRect, wrapFlags, line.translation);
			p.restore();
		}
	}
	p.setOpacity(1.);

	const auto customBg = (PlayerCustomization::Instance().settings().bgMode
		!= PlayerBgMode::Adaptive);
	const auto fade = (Glass() || customBg)
		? 0
		: std::min(padding.top(), std::max(0, height() / 5));
	if (fade > 0) {
		const auto bg = PageColor();
		auto transparent = bg;
		transparent.setAlpha(0);
		auto upper = QLinearGradient(0, 0, 0, fade);
		upper.setColorAt(0., bg);
		upper.setColorAt(1., transparent);
		p.fillRect(0, 0, width(), fade, upper);
		auto lower = QLinearGradient(0, height() - fade, 0, height());
		lower.setColorAt(0., transparent);
		lower.setColorAt(1., bg);
		p.fillRect(0, height() - fade, width(), fade, lower);
	}
}

// Holds the page on screen. A new page slides in over the old one, both
// drawn from snapshots, and only then becomes a live widget again.
class PageStack final : public Ui::RpWidget {
public:
	using RpWidget::RpWidget;

	void showPage(object_ptr<Ui::RpWidget> page, int direction);

protected:
	void resizeEvent(QResizeEvent *e) override;
	void paintEvent(QPaintEvent *e) override;

private:
	void finish();

	object_ptr<Ui::RpWidget> _page = { nullptr };
	QPixmap _old;
	QPixmap _new;
	Ui::Animations::Simple _slide;
	int _direction = 0;

};

void PageStack::showPage(object_ptr<Ui::RpWidget> page, int direction) {
	const auto animated = _page
		&& !size().isEmpty()
		&& !anim::Disabled();
	_old = animated ? Ui::GrabWidget(_page.data()) : QPixmap();
	_page = std::move(page);
	_page->setGeometry(rect());
	_direction = direction;
	if (!animated) {
		_page->show();
		return;
	}
	_new = Ui::GrabWidget(_page.data());
	_page->hide();
	_slide.stop();
	_slide.start(
		[=] {
			update();
			if (!_slide.animating()) {
				finish();
			}
		},
		0.,
		1.,
		kSlideDuration,
		anim::easeOutCubic);
	update();
}

void PageStack::finish() {
	_old = _new = QPixmap();
	if (_page) {
		_page->show();
	}
	update();
}

void PageStack::resizeEvent(QResizeEvent *e) {
	if (_page) {
		_page->setGeometry(rect());
	}
}

void PageStack::paintEvent(QPaintEvent *e) {
	if (_old.isNull() && _new.isNull()) {
		return;
	}
	auto p = QPainter(this);
	const auto progress = _slide.value(1.);
	const auto shift = st::hoursgramMusicSlideShift;
	const auto direction = (_direction == 0) ? 1 : _direction;
	if (!_old.isNull()) {
		p.setOpacity(1. - progress);
		p.drawPixmap(
			QPointF(0, -direction * shift * progress),
			_old);
	}
	if (!_new.isNull()) {
		p.setOpacity(progress);
		p.drawPixmap(
			QPointF(0, direction * shift * (1. - progress)),
			_new);
	}
}

// One item of the side menu. The parent draws the moving highlight under
// the items, so an item only blends its text and icon towards the colors
// that stand on the accent.
class NavButton final : public Ui::RippleButton {
public:
	NavButton(
		QWidget *parent,
		QString text,
		const style::icon &icon,
		const style::icon &iconActive);

	void setText(const QString &text);
	void setCount(int count);
	void setActive(float64 progress);
	void setPlaying(bool playing);

protected:
	void paintEvent(QPaintEvent *e) override;
	void onStateChanged(State was, StateChangeSource source) override;
	QImage prepareRippleMask() const override;

private:
	QString _text;
	QString _count;
	const style::icon &_icon;
	const style::icon &_iconActive;
	Ui::Animations::Simple _over;
	Ui::Animations::Basic _equalizer;
	float64 _active = 0.;
	bool _wasOver = false;
	bool _playing = false;

};

NavButton::NavButton(
	QWidget *parent,
	QString text,
	const style::icon &icon,
	const style::icon &iconActive)
: RippleButton(parent, st::hoursgramPlaylistRipple)
, _text(std::move(text))
, _icon(icon)
, _iconActive(iconActive) {
	resize(width(), st::hoursgramMusicNavHeight);
	_equalizer.init([=] { update(); });
}

void NavButton::setText(const QString &text) {
	if (_text != text) {
		_text = text;
		update();
	}
}

void NavButton::setCount(int count) {
	const auto text = count ? QString::number(count) : QString();
	if (_count != text) {
		_count = text;
		update();
	}
}

void NavButton::setActive(float64 progress) {
	if (_active != progress) {
		_active = progress;
		update();
	}
}

void NavButton::setPlaying(bool playing) {
	if (_playing == playing) {
		return;
	}
	_playing = playing;
	if (_playing) {
		_equalizer.start();
	} else {
		_equalizer.stop();
	}
	update();
}

void NavButton::onStateChanged(State was, StateChangeSource source) {
	RippleButton::onStateChanged(was, source);
	const auto over = isOver();
	if (_wasOver != over) {
		_wasOver = over;
		_over.start(
			[=] { update(); },
			over ? 0. : 1.,
			over ? 1. : 0.,
			kHoverDuration);
	}
}

QImage NavButton::prepareRippleMask() const {
	return Ui::RippleAnimation::RoundRectMask(
		size(),
		st::hoursgramMusicNavRadius);
}

void NavButton::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	const auto over = _over.value(isOver() ? 1. : 0.) * (1. - _active);
	if (over > 0.) {
		auto hq = PainterHighQualityEnabler(p);
		auto color = Glass() ? GlassHover(over) : st::windowBgOver->c;
		if (!Glass()) {
			color.setAlphaF(color.alphaF() * over);
		}
		p.setPen(Qt::NoPen);
		p.setBrush(color);
		p.drawRoundedRect(
			rect(),
			st::hoursgramMusicNavRadius,
			st::hoursgramMusicNavRadius);
	}
	paintRipple(p, 0, 0);

	const auto iconTop = (height() - _icon.height()) / 2;
	const auto iconLeft = st::hoursgramMusicNavIconLeft;
	if (_active < 1.) {
		p.setOpacity(1. - _active);
		_icon.paint(p, iconLeft, iconTop, width());
	}
	if (_active > 0.) {
		p.setOpacity(_active);
		_iconActive.paint(p, iconLeft, iconTop, width());
	}
	p.setOpacity(1.);

	const auto fg = anim::color(st::windowBoldFg, st::activeButtonFg, _active);
	const auto sub = anim::color(
		st::windowSubTextFg,
		st::activeButtonFg,
		_active);
	const auto left = st::hoursgramMusicNavTextLeft;
	auto right = st::hoursgramMusicNavIconLeft;
	if (_playing) {
		const auto size = st::hoursgramMusicRowEqHeight * 2;
		PaintEqualizer(
			p,
			QRect(width() - right - size, 0, size, height()),
			sub,
			true);
		right += size;
	} else if (!_count.isEmpty()) {
		p.setPen(sub);
		p.setFont(st::hoursgramMusicNavCountFont);
		const auto countWidth = st::hoursgramMusicNavCountFont->width(_count);
		p.drawText(
			width() - right - countWidth,
			(height() - st::hoursgramMusicNavCountFont->height) / 2
				+ st::hoursgramMusicNavCountFont->ascent,
			_count);
		right += countWidth + st::hoursgramMusicNavIconLeft;
	}
	p.setPen(fg);
	p.setFont(st::hoursgramMusicNavFont);
	const auto available = width() - left - right;
	p.drawText(
		left,
		(height() - st::hoursgramMusicNavFont->height) / 2
			+ st::hoursgramMusicNavFont->ascent,
		st::hoursgramMusicNavFont->elided(_text, std::max(available, 0)));
}

struct Choice {
	Section section = Section::Home;
	uint64 playlistId = 0;

	friend inline bool operator==(Choice, Choice) = default;
};

// The side menu: the main sections, then the playlists of the account.
// The highlight of the chosen item glides to the next one.
class SideMenu final : public Ui::RpWidget {
public:
	SideMenu(QWidget *parent, not_null<Main::Session*> session);

	void setChosen(Choice choice);
	[[nodiscard]] rpl::producer<Choice> chosen() const {
		return _chosen.events();
	}
	[[nodiscard]] rpl::producer<> createRequests() const {
		return _createRequests.events();
	}
	[[nodiscard]] rpl::producer<std::pair<uint64, QPoint>> menuRequests()
	const {
		return _menuRequests.events();
	}

protected:
	int resizeGetHeight(int newWidth) override;
	void paintEvent(QPaintEvent *e) override;

private:
	struct Item {
		Choice choice;
		not_null<NavButton*> button;
	};

	void rebuildPlaylists();
	void refreshActive();
	void refreshPlaying();
	[[nodiscard]] NavButton *buttonFor(Choice choice) const;
	NavButton *addItem(
		Choice choice,
		QString text,
		const style::icon &icon,
		const style::icon &iconActive);

	const not_null<Main::Session*> _session;
	std::vector<Item> _main;
	std::vector<Item> _playlists;
	object_ptr<Ui::IconButton> _add;
	Choice _choice;
	Ui::Animations::Simple _highlight;
	int _highlightFrom = -1;
	int _highlightTo = -1;
	int _sectionTop = 0;
	rpl::event_stream<Choice> _chosen;
	rpl::event_stream<> _createRequests;
	rpl::event_stream<std::pair<uint64, QPoint>> _menuRequests;

};

SideMenu::SideMenu(QWidget *parent, not_null<Main::Session*> session)
: RpWidget(parent)
, _session(session)
, _add(this, st::hoursgramMusicNavAdd) {
	addItem(
		{ Section::Home },
		Tr("Fresh wave", "Свежая волна"),
		st::hoursgramMusicNavHome,
		st::hoursgramMusicNavHomeActive);
	addItem(
		{ Section::Search },
		Tr("Search", "Поиск"),
		st::hoursgramMusicNavSearch,
		st::hoursgramMusicNavSearchActive);
	addItem(
		{ Section::Saved },
		Tr("My music", "Моя музыка"),
		st::hoursgramMusicNavSaved,
		st::hoursgramMusicNavSavedActive);
	addItem(
		{ Section::NowPlaying },
		Tr("Now playing", "Сейчас играет"),
		st::hoursgramMusicNavNow,
		st::hoursgramMusicNavNowActive);
	_main = base::take(_playlists);

	_add->setClickedCallback([=] {
		_createRequests.fire({});
	});
	_add->show();

	rebuildPlaylists();
	Playlists::Instance().changes() | rpl::on_next([=] {
		rebuildPlaylists();
	}, lifetime());

	rpl::merge(
		Player()->trackChanged() | rpl::to_empty,
		Player()->updatedNotifier() | rpl::to_empty
	) | rpl::on_next([=] {
		refreshPlaying();
	}, lifetime());
}

NavButton *SideMenu::addItem(
		Choice choice,
		QString text,
		const style::icon &icon,
		const style::icon &iconActive) {
	const auto button = Ui::CreateChild<NavButton>(
		this,
		std::move(text),
		icon,
		iconActive);
	button->setAcceptBoth(true);
	button->clicks() | rpl::on_next([=](Qt::MouseButton which) {
		if (which == Qt::RightButton) {
			if (choice.section == Section::Playlist) {
				_menuRequests.fire({ choice.playlistId, QCursor::pos() });
			}
			return;
		}
		_chosen.fire_copy(choice);
	}, button->lifetime());
	button->show();
	_playlists.push_back({ choice, button });
	return button;
}

void SideMenu::rebuildPlaylists() {
	for (const auto &item : base::take(_playlists)) {
		delete item.button.get();
	}
	const auto account = AccountOf(_session);
	for (const auto &playlist : Playlists::Instance().list(account)) {
		const auto button = addItem(
			{ Section::Playlist, playlist.id },
			playlist.title,
			st::hoursgramMusicNavPlaylist,
			st::hoursgramMusicNavPlaylistActive);
		button->setCount(int(playlist.tracks.size()));
	}
	resizeToWidth(width());
	_highlightFrom = _highlightTo = -1;
	refreshActive();
	update();
}

NavButton *SideMenu::buttonFor(Choice choice) const {
	for (const auto &list : { &_main, &_playlists }) {
		for (const auto &item : *list) {
			if (item.choice == choice) {
				return item.button;
			}
		}
	}
	return nullptr;
}

void SideMenu::setChosen(Choice choice) {
	if (choice.section != Section::Playlist) {
		choice.playlistId = 0;
	}
	if (_choice == choice) {
		return;
	}
	const auto from = buttonFor(_choice);
	const auto to = buttonFor(choice);
	_choice = choice;
	_highlightFrom = from ? from->y() : (to ? to->y() : -1);
	_highlightTo = to ? to->y() : -1;
	_highlight.stop();
	if (from && to) {
		_highlight.start(
			[=] { refreshActive(); update(); },
			0.,
			1.,
			kSelectDuration,
			anim::easeOutCubic);
	}
	refreshActive();
	update();
}

void SideMenu::refreshActive() {
	const auto to = buttonFor(_choice);
	if (to) {
		_highlightTo = to->y();
	}
	const auto progress = _highlight.value(1.);
	const auto top = (_highlightFrom < 0 || _highlightTo < 0)
		? _highlightTo
		: anim::interpolate(_highlightFrom, _highlightTo, progress);
	for (const auto &list : { &_main, &_playlists }) {
		for (const auto &item : *list) {
			const auto distance = std::abs(item.button->y() - top);
			const auto height = item.button->height();
			const auto active = (top < 0)
				? 0.
				: std::clamp(1. - float64(distance) / height, 0., 1.);
			item.button->setActive(active);
		}
	}
}

void SideMenu::refreshPlaying() {
	const auto audio = Player()->current(kType);
	const auto state = Player()->getState(kType);
	const auto playing = audio.audio()
		&& (state.id == audio)
		&& Media::Player::ShowPauseIcon(state.state);
	if (const auto button = buttonFor({ Section::NowPlaying })) {
		button->setPlaying(playing);
	}
}

int SideMenu::resizeGetHeight(int newWidth) {
	const auto padding = st::hoursgramMusicNavPadding;
	const auto inner = newWidth - padding.left() - padding.right();
	auto top = padding.top();
	for (const auto &item : _main) {
		item.button->setGeometry(
			padding.left(),
			top,
			inner,
			st::hoursgramMusicNavHeight);
		top += st::hoursgramMusicNavHeight;
	}
	top += st::hoursgramMusicGap;
	_sectionTop = top;
	_add->moveToRight(
		padding.right(),
		top + (st::hoursgramMusicNavSectionHeight - _add->height()) / 2,
		newWidth);
	top += st::hoursgramMusicNavSectionHeight;
	for (const auto &item : _playlists) {
		item.button->setGeometry(
			padding.left(),
			top,
			inner,
			st::hoursgramMusicNavHeight);
		top += st::hoursgramMusicNavHeight;
	}
	if (_playlists.empty()) {
		top += st::hoursgramMusicNavHeight;
	}
	refreshActive();
	return top + padding.bottom();
}

void SideMenu::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	const auto padding = st::hoursgramMusicNavPadding;

	p.setPen(st::windowSubTextFg);
	p.setFont(st::hoursgramMusicNavSection);
	p.drawText(
		padding.left() + st::hoursgramMusicNavSectionLeft,
		_sectionTop
			+ (st::hoursgramMusicNavSectionHeight
				- st::hoursgramMusicNavSection->height) / 2
			+ st::hoursgramMusicNavSection->ascent,
		Tr("PLAYLISTS", "ПЛЕЙЛИСТЫ"));
	if (_playlists.empty()) {
		p.setFont(st::hoursgramMusicNavCountFont);
		p.drawText(
			padding.left() + st::hoursgramMusicNavSectionLeft,
			_sectionTop
				+ st::hoursgramMusicNavSectionHeight
				+ st::hoursgramMusicNavCountFont->ascent,
			Tr("Press + to create one", "Нажмите +, чтобы создать"));
	}

	const auto progress = _highlight.value(1.);
	const auto top = (_highlightFrom < 0 || _highlightTo < 0)
		? _highlightTo
		: anim::interpolate(_highlightFrom, _highlightTo, progress);
	if (top < 0) {
		return;
	}
	const auto highlight = QRect(
		padding.left(),
		top,
		width() - padding.left() - padding.right(),
		st::hoursgramMusicNavHeight);
	if (Glass()) {
		// A pill of brighter glass with a thin line of the accent.
		PaintGlass(p, highlight, st::hoursgramMusicNavRadius, 2.2);
		auto hq = PainterHighQualityEnabler(p);
		const auto line = style::ConvertScale(3);
		const auto mark = QRectF(
			highlight.x() + style::ConvertScale(6),
			highlight.y() + highlight.height() / 4.,
			line,
			highlight.height() / 2.);
		p.setPen(Qt::NoPen);
		p.setBrush(AccentColor());
		p.drawRoundedRect(mark, line / 2., line / 2.);
		return;
	}
	auto hq = PainterHighQualityEnabler(p);
	p.setPen(Qt::NoPen);
	p.setBrush(AccentColor());
	p.drawRoundedRect(
		highlight,
		st::hoursgramMusicNavRadius,
		st::hoursgramMusicNavRadius);
}

// The bar at the bottom of the window: the track, the transport and the
// seek bar, the same player as in the chats. The play button pops a
// little whenever playback starts or stops.
class PlayerBar final : public Ui::RpWidget {
public:
	PlayerBar(QWidget *parent);

	[[nodiscard]] rpl::producer<> openRequests() const {
		return _openRequests.events();
	}
	[[nodiscard]] rpl::producer<> addRequests() const {
		return _addRequests.events();
	}
	[[nodiscard]] rpl::producer<> equalizerRequests() const {
		return _equalizerRequests.events();
	}

protected:
	void paintEvent(QPaintEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;

private:
	void updateTrack();
	void updateState(const Media::Player::TrackState &track);
	void layout();
	void setupTools();
	void refreshTools();
	void showSpeedMenu();

	Artwork _artwork;
	AudioMsgId _audio;
	QString _title;
	QString _performer;
	QString _position;
	QString _duration;
	object_ptr<Ui::AbstractButton> _info;
	object_ptr<Ui::IconButton> _previous;
	object_ptr<Ui::IconButton> _play;
	object_ptr<Ui::IconButton> _next;
	object_ptr<Ui::MediaSlider> _slider;
	object_ptr<Ui::RoundButton> _lyrics;
	object_ptr<Ui::IconButton> _add;
	object_ptr<Ui::IconButton> _order;
	object_ptr<Ui::IconButton> _repeat;
	object_ptr<Ui::IconButton> _speed;
	object_ptr<Ui::IconButton> _volumeToggle;
	object_ptr<Ui::MediaSlider> _volume;
	object_ptr<Ui::IconButton> _equalizer;
	base::unique_qptr<Ui::PopupMenu> _speedMenu;
	Ui::Animations::Simple _pop;
	crl::time _durationMs = 0;
	crl::time _seekPositionMs = -1;
	bool _playing = false;
	rpl::event_stream<> _openRequests;
	rpl::event_stream<> _addRequests;
	rpl::event_stream<> _equalizerRequests;

};

PlayerBar::PlayerBar(QWidget *parent)
: RpWidget(parent)
, _artwork([=] {
	update();
	SetTintFrom(_artwork.original());
}, true)
, _info(this)
, _previous(this, st::hoursgramMusicBarPrevious)
, _play(this, st::hoursgramMusicBarPlay)
, _next(this, st::hoursgramMusicBarSide)
, _slider(this, st::hoursgramPlayerSlider)
, _lyrics(
	this,
	rpl::single(Tr("Lyrics", "Текст")),
	st::hoursgramMusicBarAction)
, _add(this, st::hoursgramMusicNavAdd)
, _order(this, st::hoursgramMusicBarTool)
, _repeat(this, st::hoursgramMusicBarTool)
, _speed(this, st::hoursgramMusicBarTool)
, _volumeToggle(this, st::hoursgramMusicBarTool)
, _volume(this, st::hoursgramPlayerSlider)
, _equalizer(this, st::hoursgramMusicBarTool) {
	resize(width(), st::hoursgramMusicBarHeight);
	setupTools();
	_slider->resize(
		st::hoursgramMusicBarSliderWidth,
		st::hoursgramPlayerSliderHeight);
	for (const auto widget : std::initializer_list<QWidget*>{
			_info.data(),
			_previous.data(),
			_play.data(),
			_next.data(),
			_slider.data(),
			_lyrics.data(),
			_add.data() }) {
		widget->show();
	}

	_info->setClickedCallback([=] {
		_openRequests.fire({});
	});
	_lyrics->setClickedCallback([=] {
		_openRequests.fire({});
	});
	TintButton(_lyrics.data(), false);
	TintSlider(_slider.data());
	TintSlider(_volume.data());
	_add->setClickedCallback([=] {
		_addRequests.fire({});
	});
	_play->setClickedCallback([=] {
		Player()->playPause(kType);
	});
	_previous->setClickedCallback([=] {
		Player()->previous(kType);
	});
	_next->setClickedCallback([=] {
		Player()->next(kType);
	});

	_slider->setChangeProgressCallback([=](float64 value) {
		if (!_durationMs) {
			return;
		}
		_seekPositionMs = crl::time(value * _durationMs);
		_position = Ui::FormatDurationText(_seekPositionMs / 1000);
		Player()->startSeeking(kType);
		update();
	});
	_slider->setChangeFinishedCallback([=](float64 value) {
		_seekPositionMs = -1;
		if (_durationMs) {
			Player()->finishSeeking(kType, value);
		} else {
			Player()->cancelSeeking(kType);
		}
	});

	Player()->updatedNotifier(
	) | rpl::filter([](const Media::Player::TrackState &track) {
		return (track.id.type() == kType);
	}) | rpl::on_next([=](const Media::Player::TrackState &track) {
		updateTrack();
		updateState(track);
	}, lifetime());

	Player()->trackChanged(
	) | rpl::filter([](AudioMsgId::Type type) {
		return (type == kType);
	}) | rpl::on_next([=] {
		updateTrack();
	}, lifetime());

	Tint().changes.events() | rpl::on_next([=] {
		update();
	}, lifetime());

	updateTrack();
	updateState(Player()->getState(kType));
}

void PlayerBar::updateTrack() {
	const auto audio = Player()->current(kType);
	if (audio == _audio && (audio.audio() || !_title.isEmpty())) {
		return;
	}
	_audio = audio;
	if (const auto document = audio.audio()) {
		_title = TrackTitle(document);
		_performer = TrackPerformer(document);
		_artwork.setTrack(FromPlaying(audio));
	} else {
		_title = Tr("Nothing is playing", "Ничего не играет");
		_performer = Tr(
			"Pick a song from the wave or find one",
			"Выберите трек из волны или найдите свой");
		_artwork.clear();
	}
	_add->setVisible(audio.audio() != nullptr);
	update();
}

void PlayerBar::updateState(const Media::Player::TrackState &track) {
	const auto frequency = track.frequency
		? track.frequency
		: Media::Player::kDefaultFrequency;
	_durationMs = (track.length * 1000LL) / frequency;
	const auto positionMs = (track.position * 1000LL) / frequency;
	if (_seekPositionMs < 0) {
		_position = Ui::FormatDurationText(positionMs / 1000);
		_slider->setValue(_durationMs
			? (float64(positionMs) / _durationMs)
			: 0.);
	}
	_duration = Ui::FormatDurationText(_durationMs / 1000);
	_slider->setDisabled(!_durationMs);
	const auto playing = Media::Player::ShowPauseIcon(track.state);
	if (_playing != playing) {
		_playing = playing;
		_play->setIconOverride(
			playing ? &st::hoursgramMusicBarPauseIcon : nullptr,
			playing ? &st::hoursgramMusicBarPauseIcon : nullptr);
		_pop.stop();
		_pop.start([=] { update(); }, 0., 1., kPopDuration);
	}
	_previous->setDisabled(!_audio);
	_next->setDisabled(!_audio);
	update();
}

// The same settings the player bar in the chats changes, so the order, the
// repeat, the speed and the volume are one for the whole client.
void PlayerBar::setupTools() {
	for (const auto widget : std::initializer_list<QWidget*>{
			_order.data(),
			_repeat.data(),
			_speed.data(),
			_volumeToggle.data(),
			_volume.data(),
			_equalizer.data() }) {
		widget->show();
	}
	_volume->resize(
		st::hoursgramMusicBarVolumeWidth,
		st::hoursgramPlayerSliderHeight);

	_order->setClickedCallback([=] {
		using Mode = Media::OrderMode;
		auto &settings = Core::App().settings();
		settings.setPlayerOrderMode([&] {
			switch (settings.playerOrderMode()) {
			case Mode::Default: return Mode::Shuffle;
			case Mode::Shuffle: return Mode::Reverse;
			case Mode::Reverse: return Mode::Default;
			}
			return Mode::Default;
		}());
		Core::App().saveSettingsDelayed();
	});
	_repeat->setClickedCallback([=] {
		using Mode = Media::RepeatMode;
		auto &settings = Core::App().settings();
		settings.setPlayerRepeatMode([&] {
			switch (settings.playerRepeatMode()) {
			case Mode::None: return Mode::All;
			case Mode::All: return Mode::One;
			case Mode::One: return Mode::None;
			}
			return Mode::None;
		}());
		Core::App().saveSettingsDelayed();
	});
	_speed->setClickedCallback([=] {
		showSpeedMenu();
	});
	_volumeToggle->setClickedCallback([=] {
		auto &settings = Core::App().settings();
		const auto volume = (settings.songVolume() > 0)
			? 0.
			: settings.rememberedSongVolume();
		settings.setSongVolume(volume);
		Core::App().saveSettingsDelayed();
		Media::Player::mixer()->setSongVolume(volume);
	});
	_volume->setChangeProgressCallback([=](float64 value) {
		Media::Player::mixer()->setSongVolume(value);
		Core::App().settings().setSongVolume(value);
	});
	_volume->setChangeFinishedCallback([=](float64 value) {
		Media::Player::mixer()->setSongVolume(value);
		Core::App().settings().setSongVolume(value);
		Core::App().saveSettingsDelayed();
	});
	_equalizer->setClickedCallback([=] {
		_equalizerRequests.fire({});
	});

	const auto &settings = Core::App().settings();
	rpl::merge(
		settings.playerOrderModeValue() | rpl::to_empty,
		settings.playerRepeatModeValue() | rpl::to_empty,
		settings.audioPlaybackSpeedChanges() | rpl::to_empty,
		settings.songVolumeChanges() | rpl::to_empty,
		EqualizerValue() | rpl::to_empty
	) | rpl::on_next([=] {
		refreshTools();
	}, lifetime());
}

void PlayerBar::refreshTools() {
	const auto &settings = Core::App().settings();
	const auto set = [](
			const object_ptr<Ui::IconButton> &button,
			const style::icon &icon) {
		button->setIconOverride(&icon, &icon);
	};
	switch (settings.playerOrderMode()) {
	case Media::OrderMode::Shuffle:
		set(_order, st::hoursgramMusicShuffleIcon);
		break;
	case Media::OrderMode::Reverse:
		set(_order, st::hoursgramMusicReverseIcon);
		break;
	default:
		set(_order, st::hoursgramMusicOrderOffIcon);
		break;
	}
	switch (settings.playerRepeatMode()) {
	case Media::RepeatMode::All:
		set(_repeat, st::hoursgramMusicRepeatAllIcon);
		break;
	case Media::RepeatMode::One:
		set(_repeat, st::hoursgramMusicRepeatOneIcon);
		break;
	default:
		set(_repeat, st::hoursgramMusicRepeatOffIcon);
		break;
	}
	const auto speed = settings.audioPlaybackSpeed();
	set(_speed, (std::abs(speed - 1.) > 0.01)
		? st::hoursgramMusicSpeedOnIcon
		: st::hoursgramMusicSpeedOffIcon);
	const auto volume = settings.songVolume();
	set(_volumeToggle, (volume > 0.)
		? st::hoursgramMusicVolumeOnIcon
		: st::hoursgramMusicVolumeOffIcon);
	if (!_volume->isChanging()) {
		_volume->setValue(volume);
	}
	set(_equalizer, CurrentEqualizer().enabled
		? st::hoursgramMusicEqualizerOnIcon
		: st::hoursgramMusicEqualizerOffIcon);
	update();
}

void PlayerBar::showSpeedMenu() {
	_speedMenu = base::make_unique_q<Ui::PopupMenu>(
		this,
		st::popupMenuWithIcons);
	const auto current = Core::App().settings().audioPlaybackSpeed();
	for (const auto speed : { 0.5, 0.75, 1., 1.25, 1.5, 1.75, 2. }) {
		const auto chosen = (std::abs(current - speed) < 0.01);
		_speedMenu->addAction(
			QString::number(speed) + QChar(0x00D7),
			[=] {
				Core::App().settings().setAudioPlaybackSpeed(speed);
				Core::App().saveSettingsDelayed();
				Player()->updatePlaybackSpeed();
			},
			chosen ? &st::mediaPlayerMenuCheck : nullptr);
	}
	_speedMenu->popup(QCursor::pos());
}

void PlayerBar::resizeEvent(QResizeEvent *e) {
	layout();
}

void PlayerBar::layout() {
	const auto padding = st::hoursgramMusicBarPadding;
	const auto infoWidth = std::min(
		st::hoursgramMusicBarInfoWidth,
		std::max(width() / 4, 160));
	_info->setGeometry(padding.left(), 0, infoWidth, height());

	auto right = width() - padding.right();
	const auto placeRight = [&](not_null<Ui::RpWidget*> widget, int skip) {
		widget->moveToLeft(
			right - widget->width(),
			(height() - widget->height()) / 2,
			width());
		right -= widget->width() + skip;
	};
	const auto tool = st::hoursgramMusicBarToolSkip;
	placeRight(_add.data(), 8);
	placeRight(_lyrics.data(), 14);
	placeRight(_volume.data(), 8);
	placeRight(_volumeToggle.data(), tool);
	placeRight(_speed.data(), tool);
	placeRight(_equalizer.data(), 12);

	const auto middleLeft = padding.left() + infoWidth + 12;
	const auto middleRight = right;
	const auto middleWidth = std::max(middleRight - middleLeft, 1);
	const auto center = middleLeft + middleWidth / 2;

	const auto controlsH = _play->height();
	const auto sliderH = st::hoursgramPlayerSliderHeight;
	const auto rowGap = 6;
	const auto stackTop = std::max((height() - (controlsH + rowGap + sliderH)) / 2, 4);
	const auto innerGap = 10;
	const auto outerGap = 8;
	_play->moveToLeft(center - _play->width() / 2, stackTop, width());
	_previous->moveToLeft(
		_play->x() - innerGap - _previous->width(),
		stackTop + (controlsH - _previous->height()) / 2,
		width());
	_next->moveToLeft(
		_play->x() + _play->width() + innerGap,
		stackTop + (controlsH - _next->height()) / 2,
		width());
	_order->moveToLeft(
		_previous->x() - outerGap - _order->width(),
		stackTop + (controlsH - _order->height()) / 2,
		width());
	_repeat->moveToLeft(
		_next->x() + _next->width() + outerGap,
		stackTop + (controlsH - _repeat->height()) / 2,
		width());

	const auto timeWidth = st::hoursgramMusicBarTimeWidth;
	const auto timeGap = 8;
	const auto sliderWidth = std::max(
		std::min(
			st::hoursgramMusicBarSliderWidth,
			middleWidth - 2 * (timeWidth + timeGap)),
		48);
	_slider->setGeometry(
		center - sliderWidth / 2,
		stackTop + controlsH + rowGap,
		sliderWidth,
		sliderH);
}

void PlayerBar::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	auto hq = PainterHighQualityEnabler(p);
	if (Glass()) {
		PaintGlass(p, rect(), st::hoursgramMusicCardRadius, 1.15);
	} else {
		p.setPen(Qt::NoPen);
		p.setBrush(CardColor());
		p.drawRoundedRect(
			rect(),
			st::hoursgramMusicCardRadius,
			st::hoursgramMusicCardRadius);
	}

	const auto padding = st::hoursgramMusicBarPadding;
	const auto size = st::hoursgramMusicBarCover;
	const auto cover = QRect(
		padding.left(),
		(height() - size) / 2,
		size,
		size);
	_artwork.paint(
		p,
		cover,
		st::hoursgramMusicBarCoverRadius,
		st::hoursgramMusicRowCoverIcon,
		st::windowBgRipple->c);

	const auto left = cover.x() + size + st::hoursgramMusicRowCoverSkip;
	const auto available = _info->x() + _info->width() - left;
	if (available > 0) {
		const auto &titleFont = st::hoursgramMusicBarTitle;
		const auto &subFont = st::hoursgramMusicBarSub;
		const auto skip = st::hoursgramMusicRowLinesSkip;
		const auto top = (height()
			- titleFont->height
			- skip
			- subFont->height) / 2;
		p.setPen(st::windowBoldFg);
		p.setFont(titleFont);
		p.drawText(
			left,
			top + titleFont->ascent,
			titleFont->elided(_title, available));
		p.setPen(st::windowSubTextFg);
		p.setFont(subFont);
		p.drawText(
			left,
			top + titleFont->height + skip + subFont->ascent,
			subFont->elided(_performer, available));
	}

	// Subtle unified accent pill behind active tool buttons so shuffle,
	// repeat, speed and equalizer share the exact same color as play/sliders.
	const auto &settings = Core::App().settings();
	const auto accent = _audio ? AccentColor() : st::windowBgActive->c;
	const auto paintToolPill = [&](const object_ptr<Ui::IconButton> &btn, bool active) {
		if (!active || !btn->isVisible()) {
			return;
		}
		auto pill = accent;
		pill.setAlpha(52);
		p.setPen(Qt::NoPen);
		p.setBrush(pill);
		const auto r = QRectF(btn->geometry()).adjusted(1., 1., -1., -1.);
		p.drawEllipse(r);
	};
	paintToolPill(_order, settings.playerOrderMode() != Media::OrderMode::Default);
	paintToolPill(_repeat, settings.playerRepeatMode() != Media::RepeatMode::None);
	paintToolPill(_speed, std::abs(settings.audioPlaybackSpeed() - 1.) > 0.01);
	paintToolPill(_equalizer, CurrentEqualizer().enabled);

	const auto pop = _pop.animating()
		? std::sin(kPi * _pop.value(1.)) * 0.12
		: 0.;
	const auto play = QRectF(_play->geometry());
	const auto center = play.center();
	const auto radius = (play.width() / 2.) * (1. + pop);
	p.setPen(Qt::NoPen);
	p.setBrush(_audio ? AccentColor() : st::windowBgRipple->c);
	p.drawEllipse(center, radius, radius);

	if (_audio) {
		const auto timeWidth = st::hoursgramMusicBarTimeWidth;
		const auto timeGap = 8;
		const auto slider = _slider->geometry();
		const auto leftLimit = _info->x() + _info->width() + 6;
		const auto posX = slider.x() - timeGap - timeWidth;
		if (posX >= leftLimit) {
			p.setPen(st::windowSubTextFg);
			p.setFont(st::hoursgramMusicRowSub);
			p.drawText(
				QRect(posX, slider.y(), timeWidth, slider.height()),
				_position,
				style::al_right);
			p.drawText(
				QRect(slider.x() + slider.width() + timeGap, slider.y(), timeWidth, slider.height()),
				_duration,
				style::al_left);
		}
	}
}

// The name of the window in its title: the brand and the section on one
// line, in two weights. It lets the mouse through, so that the window can
// still be dragged by it.
class Logo final : public Ui::RpWidget {
public:
	explicit Logo(QWidget *parent) : RpWidget(parent) {
		setAttribute(Qt::WA_TransparentForMouseEvents);
		resize(st::hoursgramMusicLogoWidth, st::hoursgramMusicLogoSize);
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		const auto &title = st::hoursgramMusicLogoTitle;
		const auto &sub = st::hoursgramMusicLogoSub;
		const auto brand = u"HorusGram"_q;
		const auto brandWidth = title->width(brand) + title->spacew;
		const auto baseline = (height() - title->height) / 2 + title->ascent;
		p.setPen(st::windowBoldFg);
		p.setFont(title);
		p.drawText(0, baseline, brand);
		p.setPen(st::windowSubTextFg);
		p.setFont(sub);
		p.drawText(
			brandWidth,
			baseline,
			sub->elided(
				Tr("Music", "Музыка"),
				std::max(width() - brandWidth, 0)));
	}

};

// The search pill: a rounded field with the glass on the left.
class SearchPill final : public Ui::RpWidget {
public:
	explicit SearchPill(QWidget *parent);

	[[nodiscard]] not_null<Ui::InputField*> field() const {
		return _field.data();
	}

protected:
	void paintEvent(QPaintEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;

private:
	object_ptr<Ui::InputField> _field;
	Ui::Animations::Simple _focus;
	bool _focused = false;

};

SearchPill::SearchPill(QWidget *parent)
: RpWidget(parent)
, _field(
	this,
	st::hoursgramMusicSearch,
	rpl::single(Tr(
		"Search songs and artists in Telegram",
		"Найти трек или исполнителя в Telegram"))) {
	resize(width(), st::hoursgramMusicSearchHeight);
	_field->show();
	_field->focusedChanges() | rpl::on_next([=](bool focused) {
		_focused = focused;
		_focus.start(
			[=] { update(); },
			focused ? 0. : 1.,
			focused ? 1. : 0.,
			kHoverDuration);
	}, lifetime());
}

void SearchPill::resizeEvent(QResizeEvent *e) {
	_field->setGeometry(rect());
}

void SearchPill::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	auto hq = PainterHighQualityEnabler(p);
	const auto focus = _focus.value(_focused ? 1. : 0.);
	const auto radius = height() / 2.;
	if (Glass()) {
		PaintGlass(p, rect(), radius, 1.2 + focus * 0.6);
	} else {
		p.setPen(Qt::NoPen);
		p.setBrush(
			anim::color(st::windowBgOver, st::windowBgRipple, focus * 0.5));
		p.drawRoundedRect(rect(), radius, radius);
	}
	if (focus > 0.) {
		auto pen = QPen(AccentColor());
		pen.setWidthF(style::ConvertScaleExact(1.5));
		auto color = pen.color();
		color.setAlphaF(focus);
		pen.setColor(color);
		p.setPen(pen);
		p.setBrush(Qt::NoBrush);
		const auto half = pen.widthF() / 2.;
		p.drawRoundedRect(
			QRectF(rect()).marginsRemoved({ half, half, half, half }),
			radius - half,
			radius - half);
	}
	const auto &icon = st::hoursgramMusicSearchIcon;
	icon.paint(
		p,
		st::hoursgramMusicSearchIconLeft,
		(height() - icon.height()) / 2,
		width());
}

// A page that scrolls: the content column keeps the page padding and is
// as wide as the scroll area.
struct ScrollPage {
	object_ptr<Ui::RpWidget> widget;
	not_null<Ui::VerticalLayout*> content;
	not_null<Ui::ScrollArea*> scroll;
};

[[nodiscard]] ScrollPage MakeScrollPage(QWidget *parent) {
	auto widget = object_ptr<Ui::RpWidget>(parent);
	const auto raw = widget.data();
	const auto scroll = Ui::CreateChild<Ui::ScrollArea>(
		raw,
		st::defaultScrollArea);
	const auto content = scroll->setOwnedWidget(
		object_ptr<Ui::VerticalLayout>(scroll)).data();
	raw->sizeValue() | rpl::on_next([=](QSize size) {
		scroll->setGeometry(QRect(QPoint(), size));
		content->resizeToWidth(size.width());
	}, raw->lifetime());
	scroll->show();
	return { std::move(widget), content, scroll };
}

[[nodiscard]] style::margins PageMargins() {
	const auto padding = st::hoursgramMusicPagePadding;
	return { padding.left(), 0, padding.right(), 0 };
}

void AddSkipTo(not_null<Ui::VerticalLayout*> layout, int height) {
	layout->add(object_ptr<Ui::FixedHeightWidget>(layout, height));
}

void AddEmptyText(
		not_null<Ui::VerticalLayout*> layout,
		const QString &text) {
	layout->add(
		object_ptr<Ui::FlatLabel>(
			layout,
			rpl::single(text),
			st::hoursgramMusicEmpty),
		st::hoursgramMusicEmptyPadding);
}

class MusicWindow;

// What every page needs from the window around it.
struct Context {
	not_null<Window::SessionController*> controller;
	not_null<Main::Session*> session;
	std::shared_ptr<Ui::Show> show;
	Fn<void(Section, uint64)> open;
	Fn<void(QueueTrack, uint64)> trackMenu;
	Fn<void(Album)> openAlbum;
	Fn<void()> back;
};

// Fills the layout with rows for the tracks; a click plays the list from
// that row on. The rows follow the player and the queue by themselves.
void FillTracks(
		not_null<Ui::VerticalLayout*> layout,
		const Context &context,
		std::vector<QueueTrack> tracks,
		uint64 playlistId,
		bool numbered) {
	// The layout lives longer than its rows: a page clears it and fills it
	// again as results come. So the rows are watched, and the subscription
	// goes with them.
	auto rows = std::make_shared<std::vector<QPointer<TrackRow>>>();
	const auto shared = std::make_shared<std::vector<QueueTrack>>(
		std::move(tracks));
	const auto session = context.session;
	const auto menu = context.trackMenu;
	constexpr auto kChunkSize = 80;
	const auto total = int(shared->size());
	const auto shown = std::make_shared<int>(0);
	const auto appendChunk = std::make_shared<Fn<void()>>();
	*appendChunk = [=] {
		const auto start = *shown;
		const auto end = std::min(total, start + kChunkSize);
		for (auto idx = start; idx < end; ++idx) {
			const auto row = layout->add(
				object_ptr<TrackRow>(layout, (*shared)[idx], numbered ? (idx + 1) : 0),
				PageMargins());
			row->setClickedCallback([=] {
				ActivateTrack(session, *shared, idx);
			});
			if (menu) {
				row->setMenuCallback([=] {
					menu(row->track(), playlistId);
				});
			}
			rows->push_back(QPointer<TrackRow>(row));
		}
		*shown = end;
		if (end < total) {
			const auto rem = total - end;
			const auto moreWrap = layout->add(
				object_ptr<Ui::VerticalLayout>(layout));
			const auto moreBtn = moreWrap->add(
				object_ptr<Ui::RoundButton>(
					moreWrap,
					rpl::single(Tr(
						"Show more (%1)",
						"Показать ещё (%1)").arg(rem)),
					st::hoursgramMusicActionSecondary),
				PageMargins());
			moreBtn->setClickedCallback([=] {
				delete moreWrap;
				(*appendChunk)();
			});
		}
	};
	(*appendChunk)();
	if (rows->empty()) {
		return;
	}
	const auto owner = rows->front().data();
	const auto refresh = [=] {
		for (const auto &row : *rows) {
			if (row) {
				row->refreshState();
			}
		}
	};
	rpl::merge(
		Player()->trackChanged() | rpl::to_empty,
		Player()->updatedNotifier() | rpl::to_empty,
		Queue::Instance().changes()
	) | rpl::on_next(refresh, owner->lifetime());
}

[[nodiscard]] object_ptr<Ui::RpWidget> CreateHomePage(
		QWidget *parent,
		const Context &context) {
	auto page = MakeScrollPage(parent);
	const auto content = page.content;
	const auto session = context.session;
	AddSkipTo(content, st::hoursgramMusicPagePadding.top());

	// The wave of HorusGram comes from SoundCloud: the banner and what is
	// trending there go first, the releases and the chart of Apple Music
	// follow. Without SoundCloud the banner shows the new releases.
	const auto heroBody = content->add(
		object_ptr<Ui::VerticalLayout>(content));

	// HorusGram Personal Wave + Multi-Platform Playlist Importer + APIs bar.
	const auto controlsRow = content->add(
		object_ptr<Ui::FixedHeightWidget>(
			content,
			st::hoursgramMusicActionHeight),
		PageMargins());
	const auto myWaveBtn = Ui::CreateChild<Ui::RoundButton>(
		controlsRow,
		rpl::single(Tr("My Wave", "Моя Волна")),
		st::hoursgramMusicAction);
	const auto waveMixerBtn = Ui::CreateChild<Ui::RoundButton>(
		controlsRow,
		rpl::single(Tr("Wave mixer", "Настроить Волну")),
		st::hoursgramMusicActionSecondary);
	const auto importBtn = Ui::CreateChild<Ui::RoundButton>(
		controlsRow,
		rpl::single(Tr("Import by link", "Импорт по ссылке")),
		st::hoursgramMusicActionSecondary);
	const auto apisBtn = Ui::CreateChild<Ui::RoundButton>(
		controlsRow,
		rpl::single(Tr("Platform APIs", "API площадок")),
		st::hoursgramMusicActionSecondary);
	const auto homeBtns = std::vector<Ui::RoundButton*>{
		myWaveBtn,
		waveMixerBtn,
		importBtn,
		apisBtn,
	};
	TintButton(myWaveBtn, true);
	TintButton(waveMixerBtn, false);
	TintButton(importBtn, false);
	TintButton(apisBtn, false);
	for (const auto b : homeBtns) {
		b->show();
	}
	rpl::combine(
		myWaveBtn->widthValue(),
		waveMixerBtn->widthValue(),
		importBtn->widthValue(),
		apisBtn->widthValue()
	) | rpl::on_next([=](int, int, int, int) {
		auto left = 0;
		for (const auto b : homeBtns) {
			b->moveToLeft(left, 0, controlsRow->width());
			left += b->width() + st::hoursgramMusicActionSkip;
		}
	}, controlsRow->lifetime());
	AddSkipTo(content, st::hoursgramMusicSectionSkip);

	const auto waveBody = content->add(
		object_ptr<Ui::VerticalLayout>(content));
	struct HomeState {
		std::optional<std::vector<ScTrack>> soundcloud;
		std::optional<std::vector<ChartTrack>> fresh;
		bool heroShown = false;
	};
	const auto home = std::make_shared<HomeState>();

	myWaveBtn->setClickedCallback([=] {
		std::vector<QueueTrack> discovery;
		if (home->soundcloud) {
			for (const auto &sc : *home->soundcloud) {
				discovery.push_back(FromSoundCloud(sc));
			}
		}
		if (home->fresh) {
			for (const auto &ch : *home->fresh) {
				discovery.push_back(FromChart(ch));
			}
		}
		auto queue = PersonalWave::Instance().buildQueue(session, discovery, 80);
		if (queue.empty()) {
			context.show->showToast(Tr(
				"Add likes, import playlists, or wait for recommendations to start My Wave.",
				"Добавьте лайки, импортируйте плейлист или включите треки, чтобы собрать «Мою Волну»."));
			return;
		}
		ActivateTrack(session, std::move(queue), 0);
	});
	waveMixerBtn->setClickedCallback([=] {
		ShowWaveMixerBox(context.show, session);
	});
	importBtn->setClickedCallback([=] {
		ShowImportPlaylistBox(context.show, session, [=](uint64 playlistId) {
			context.open(Section::Playlist, playlistId);
		});
	});
	apisBtn->setClickedCallback([=] {
		ShowPlatformApisBox(context.show);
	});
	const auto showHero = [=] {
		if (home->heroShown || !home->soundcloud) {
			return;
		}
		auto queue = std::vector<QueueTrack>();
		auto covers = std::vector<ChartTrack>();
		if (!home->soundcloud->empty()) {
			for (const auto &track : *home->soundcloud) {
				queue.push_back(FromSoundCloud(track));
				covers.push_back(queue.back().chart);
			}
		} else if (home->fresh && !home->fresh->empty()) {
			for (const auto &track : *home->fresh) {
				if (int(queue.size()) >= kMaxFreshCards) {
					break;
				}
				queue.push_back(FromChart(track));
			}
			covers = *home->fresh;
		} else {
			return;
		}
		home->heroShown = true;
		const auto shared = std::make_shared<std::vector<QueueTrack>>(
			std::move(queue));
		const auto hero = heroBody->add(
			object_ptr<HeroBanner>(heroBody, std::move(covers)),
			PageMargins());
		hero->playRequests() | rpl::on_next([=] {
			ActivateTrack(session, *shared, 0);
		}, hero->lifetime());
		AddSkipTo(heroBody, st::hoursgramMusicSectionSkip);
	};
	SoundCloudWave(crl::guard(waveBody, [=](ScSearchResult found) {
		home->soundcloud = found.tracks;
		showHero();
		if (found.tracks.empty()) {
			return;
		}
		waveBody->add(
			object_ptr<PageHeader>(
				waveBody,
				Tr("SoundCloud wave", "Волна SoundCloud"),
				Tr(
					"Trending on SoundCloud now, plays right away",
					"Что слушают на SoundCloud прямо сейчас"),
				false),
			PageMargins());
		AddSkipTo(waveBody, st::hoursgramMusicHeaderButtonsSkip);
		auto tracks = std::vector<QueueTrack>();
		tracks.reserve(found.tracks.size());
		for (const auto &track : found.tracks) {
			tracks.push_back(FromSoundCloud(track));
		}
		FillTracks(waveBody, context, std::move(tracks), 0, true);
		AddSkipTo(waveBody, st::hoursgramMusicSectionSkip);
		waveBody->resizeToWidth(content->width());
	}));

	const auto body = content->add(object_ptr<Ui::VerticalLayout>(content));
	const auto loading = body->add(
		object_ptr<Skeleton>(body, st::hoursgramMusicSkeleton),
		PageMargins());
	const auto fill = [=](FreshWave wave) {
		body->clear();
		if (!wave.failed) {
			home->fresh = wave.fresh;
			showHero();
		}
		if (wave.failed) {
			AddEmptyText(body, Tr(
				"Could not load the charts. "
				"Check the connection and open the page again.",
				"Не удалось загрузить чарты. "
				"Проверьте подключение и откройте страницу ещё раз."));
			return;
		}
		auto fresh = std::vector<QueueTrack>();
		for (const auto &track : wave.fresh) {
			if (int(fresh.size()) >= kMaxFreshCards) {
				break;
			}
			fresh.push_back(FromChart(track));
		}
		const auto freshShared = std::make_shared<std::vector<QueueTrack>>(
			fresh);
		body->add(
			object_ptr<PageHeader>(
				body,
				Tr("New releases", "Новые релизы"),
				Tr(
					"Out in the last weeks, newest first",
					"Вышли за последние недели, сначала самые новые"),
				false),
			PageMargins());
		AddSkipTo(body, st::hoursgramMusicHeaderButtonsSkip);
		const auto grid = body->add(
			object_ptr<CardsGrid>(body),
			PageMargins());
		auto index = 0;
		for (const auto &track : fresh) {
			const auto card = Ui::CreateChild<ChartCard>(grid, track);
			card->setClickedCallback([=] {
				ActivateTrack(session, *freshShared, index);
			});
			card->show();
			grid->add(card);
			++index;
		}
		grid->resizeToWidth(grid->width());
		rpl::merge(
			Player()->trackChanged() | rpl::to_empty,
			Player()->updatedNotifier() | rpl::to_empty,
			Queue::Instance().changes()
		) | rpl::on_next([=] {
			for (const auto &card : grid->cards()) {
				card->refreshState();
			}
		}, grid->lifetime());

		AddSkipTo(body, st::hoursgramMusicSectionSkip);
		body->add(
			object_ptr<PageHeader>(
				body,
				Tr("Top songs", "Чарт"),
				Tr(
					"What is played the most right now",
					"Самое популярное прямо сейчас"),
				false),
			PageMargins());
		AddSkipTo(body, st::hoursgramMusicHeaderButtonsSkip);
		auto chart = std::vector<QueueTrack>();
		chart.reserve(wave.chart.size());
		for (const auto &track : wave.chart) {
			chart.push_back(FromChart(track));
		}
		FillTracks(body, context, std::move(chart), 0, true);
		AddSkipTo(body, st::hoursgramMusicPagePadding.bottom());
	};
	(void)loading;
	LoadFreshWave(crl::guard(body, fill));
	return std::move(page.widget);
}

[[nodiscard]] object_ptr<Ui::RpWidget> CreateListPage(
		QWidget *parent,
		const Context &context,
		QString title,
		QString about,
		Fn<void(Fn<void(std::vector<AudioMsgId>)>)> load,
		QString empty) {
	auto page = MakeScrollPage(parent);
	const auto content = page.content;
	AddSkipTo(content, st::hoursgramMusicPagePadding.top());
	const auto header = content->add(
		object_ptr<PageHeader>(content, title, about, true),
		PageMargins());
	AddSkipTo(content, st::hoursgramMusicSectionSkip);
	const auto body = content->add(object_ptr<Ui::VerticalLayout>(content));
	body->add(
		object_ptr<Skeleton>(body, st::hoursgramMusicSkeleton),
		PageMargins());
	if (!load) {
		body->clear();
		AddEmptyText(body, empty);
		return std::move(page.widget);
	}
	load(crl::guard(body, [=](std::vector<AudioMsgId> found) {
		body->clear();
		if (found.empty()) {
			AddEmptyText(body, empty);
			return;
		}
		header->setTexts(
			title,
			about.isEmpty()
				? tr::hoursgram_PlaylistTracks(
					tr::now,
					lt_count,
					int(found.size()))
				: about);
		auto tracks = std::vector<QueueTrack>();
		tracks.reserve(found.size());
		for (const auto &audio : found) {
			tracks.push_back(FromAudio(audio));
		}
		FillTracks(body, context, std::move(tracks), 0, true);
		AddSkipTo(body, st::hoursgramMusicPagePadding.bottom());
	}));
	return std::move(page.widget);
}

// The page of a release: its cover and what is known of it, then its songs.
// "Listen" plays them in order, a click on a song plays from that song on.
[[nodiscard]] object_ptr<Ui::RpWidget> CreateAlbumPage(
		QWidget *parent,
		const Context &context,
		Album album) {
	auto page = MakeScrollPage(parent);
	const auto content = page.content;
	const auto session = context.session;
	const auto show = context.show;
	AddSkipTo(content, st::hoursgramMusicPagePadding.top());

	const auto backRow = content->add(
		object_ptr<Ui::FixedHeightWidget>(
			content,
			st::hoursgramMusicActionHeight),
		PageMargins());
	const auto back = Ui::CreateChild<Ui::RoundButton>(
		backRow,
		rpl::single(Tr("\xE2\x86\x90 Back", "\xE2\x86\x90 Назад")),
		st::hoursgramMusicActionSecondary);
	TintButton(back, false);
	back->show();
	back->moveToLeft(0, 0);
	const auto goBack = context.back;
	back->setClickedCallback([=] {
		if (goBack) {
			goBack();
		}
	});
	AddSkipTo(content, st::hoursgramMusicSectionSkip);

	const auto header = content->add(
		object_ptr<AlbumHeader>(content, album),
		PageMargins());
	AddSkipTo(content, st::hoursgramMusicSectionSkip);
	const auto body = content->add(object_ptr<Ui::VerticalLayout>(content));
	body->add(
		object_ptr<Skeleton>(body, st::hoursgramMusicSkeleton),
		PageMargins());

	const auto tracks = body->lifetime().make_state<std::vector<QueueTrack>>();
	header->play()->setClickedCallback([=] {
		if (!tracks->empty()) {
			Queue::Instance().start(session, *tracks, 0);
		}
	});
	header->shuffle()->setClickedCallback([=] {
		if (tracks->empty()) {
			return;
		}
		auto list = *tracks;
		for (auto i = int(list.size()) - 1; i > 0; --i) {
			std::swap(list[i], list[base::RandomIndex(i + 1)]);
		}
		Queue::Instance().start(session, std::move(list), 0);
	});

	LoadAlbum(album, crl::guard(body, [=](AlbumDetails details) {
		body->clear();
		if (details.failed) {
			AddEmptyText(body, Tr(
				"Could not load the songs of this album. "
				"Check the connection and open it again.",
				"Не удалось загрузить треки альбома. "
				"Проверьте подключение и откройте его ещё раз."));
			return;
		}
		header->setDetails(details);
		tracks->clear();
		tracks->reserve(details.tracks.size());
		for (const auto &track : details.tracks) {
			tracks->push_back(FromChart(track));
		}
		body->add(
			object_ptr<PageHeader>(
				body,
				Tr("Tracks", "Треки"),
				Tr(
					"Played from Telegram, one after another",
					"Играют из Telegram по очереди"),
				false),
			PageMargins());
		AddSkipTo(body, st::hoursgramMusicHeaderButtonsSkip);
		FillTracks(body, context, *tracks, 0, true);
		AddSkipTo(body, st::hoursgramMusicPagePadding.bottom());
	}));
	(void)show;
	return std::move(page.widget);
}

// The search asks the catalogs of the streaming platforms and Telegram at
// once. The platforms know the songs by name, so their results come first;
// what is found among the audio of public chats follows them.
[[nodiscard]] object_ptr<Ui::RpWidget> CreateSearchPage(
		QWidget *parent,
		const Context &context,
		QString query) {
	auto page = MakeScrollPage(parent);
	const auto content = page.content;
	AddSkipTo(content, st::hoursgramMusicPagePadding.top());
	content->add(
		object_ptr<PageHeader>(
			content,
			Tr("Search", "Поиск"),
			query,
			true),
		PageMargins());
	AddSkipTo(content, st::hoursgramMusicSectionSkip);
	const auto body = content->add(object_ptr<Ui::VerticalLayout>(content));
	if (query.trimmed().isEmpty()) {
		AddEmptyText(body, Tr(
			"Type a song or an artist in the field above.",
			"Введите название трека или исполнителя в поле выше."));
		return std::move(page.widget);
	}
	body->add(
		object_ptr<Skeleton>(body, st::hoursgramMusicSkeleton),
		PageMargins());

	struct State {
		std::optional<std::vector<ChartTrack>> catalog;
		std::optional<std::vector<AudioMsgId>> telegram;
		std::optional<std::vector<ScTrack>> soundcloud;
		QString soundcloudError;
		std::optional<ArtistAlbums> albums;
	};
	const auto state = std::make_shared<State>();
	const auto addSection = [=](QString title, QString about) {
		body->add(
			object_ptr<PageHeader>(body, title, about, false),
			PageMargins());
		AddSkipTo(body, st::hoursgramMusicHeaderButtonsSkip);
	};
	const auto fill = [=] {
		const auto allDone = state->catalog
			&& state->telegram
			&& state->soundcloud
			&& state->albums;
		const auto hasContent = (state->catalog && !state->catalog->empty())
			|| (state->telegram && !state->telegram->empty())
			|| (state->soundcloud && !state->soundcloud->empty())
			|| !state->soundcloudError.isEmpty()
			|| (state->albums && !state->albums->albums.empty());
		if (!allDone && !hasContent) {
			return;
		}
		body->clear();
		if (allDone && !hasContent) {
			AddEmptyText(body, Tr(
				"Nothing found. Try other words.",
				"Ничего не нашлось. Попробуйте другие слова."));
			return;
		}
		auto hasPrevious = false;
		if (state->albums && !state->albums->albums.empty()) {
			const auto &albums = *state->albums;
			// The artist was found: their releases come first.
			addSection(
				albums.artist,
				Tr("Albums and singles", "Альбомы и синглы"));
			const auto grid = body->add(
				object_ptr<AlbumsGrid>(body),
				PageMargins());
			const auto session = context.session;
			const auto show = context.show;
			const auto openAlbum = context.openAlbum;
			for (const auto &album : albums.albums) {
				const auto card = Ui::CreateChild<AlbumCard>(grid, album);
				card->setClickedCallback([=] {
					const auto point = card->mapFromGlobal(QCursor::pos());
					if (card->isPlayAt(point)) {
						PlayAlbum(session, show, card->album());
					} else if (openAlbum) {
						openAlbum(card->album());
					}
				});
				card->show();
				grid->add(card);
			}
			grid->resizeToWidth(grid->width());
			hasPrevious = true;
		}
		if (state->soundcloud
			&& (!state->soundcloud->empty()
				|| !state->soundcloudError.isEmpty())) {
			const auto &soundcloud = *state->soundcloud;
			if (hasPrevious) {
				AddSkipTo(body, st::hoursgramMusicSectionSkip);
			}
			addSection(
				Tr("SoundCloud", "SoundCloud"),
				Tr(
					"Streams directly from SoundCloud",
					"Воспроизводится напрямую из SoundCloud"));
			if (!soundcloud.empty()) {
				auto tracks = std::vector<QueueTrack>();
				tracks.reserve(soundcloud.size());
				for (const auto &sc : soundcloud) {
					tracks.push_back(FromSoundCloud(sc));
				}
				FillTracks(body, context, std::move(tracks), 0, true);
			} else {
				AddEmptyText(body, state->soundcloudError);
			}
			hasPrevious = true;
		}
		if (state->catalog && !state->catalog->empty()) {
			const auto &catalog = *state->catalog;
			if (hasPrevious) {
				AddSkipTo(body, st::hoursgramMusicSectionSkip);
			}
			addSection(
				Tr("On the platforms", "На площадках"),
				Tr(
					"Apple Music and Deezer, played from Telegram",
					"Apple Music и Deezer, играет из Telegram"));
			auto tracks = std::vector<QueueTrack>();
			tracks.reserve(catalog.size());
			for (const auto &track : catalog) {
				tracks.push_back(FromChart(track));
			}
			FillTracks(body, context, std::move(tracks), 0, true);
			hasPrevious = true;
		}
		if (state->telegram && !state->telegram->empty()) {
			const auto &telegram = *state->telegram;
			if (hasPrevious) {
				AddSkipTo(body, st::hoursgramMusicSectionSkip);
			}
			addSection(
				Tr("In Telegram", "В Telegram"),
				Tr(
					"Songs posted in public Telegram chats",
					"Треки из публичных чатов и каналов Telegram"));
			auto tracks = std::vector<QueueTrack>();
			tracks.reserve(telegram.size());
			for (const auto &audio : telegram) {
				tracks.push_back(FromAudio(audio));
			}
			FillTracks(body, context, std::move(tracks), 0, true);
		}
		AddSkipTo(body, st::hoursgramMusicPagePadding.bottom());
	};
	SoundCloudSearch(
		query.trimmed(),
		0,
		crl::guard(body, [=](ScSearchResult found) {
			state->soundcloud = std::move(found.tracks);
			state->soundcloudError = std::move(found.error);
			fill();
		}));
	SearchArtistAlbums(query, crl::guard(body, [=](ArtistAlbums found) {
		state->albums = std::move(found);
		fill();
	}));
	SearchCatalog(query, crl::guard(body, [=](std::vector<ChartTrack> found) {
		state->catalog = std::move(found);
		fill();
	}));
	SearchMusic(
		context.session,
		query,
		crl::guard(body, [=](std::vector<AudioMsgId> found) {
			state->telegram = std::move(found);
			fill();
		}));
	return std::move(page.widget);
}

// A playlist only remembers which message a track came from. When that
// message is not loaded yet, it is asked for, so the playlist plays after
// a restart too, without opening the chat it was added from.
[[nodiscard]] AudioMsgId ResolvePlaylistTrack(
		not_null<Main::Session*> session,
		const PlaylistTrack &track) {
	const auto item = session->data().message(track.peerId, track.msgId);
	const auto media = item ? item->media() : nullptr;
	const auto document = media ? media->document() : nullptr;
	if (document && document->id == track.documentId) {
		return AudioMsgId(document, item->fullId());
	}
	return AudioMsgId();
}

[[nodiscard]] object_ptr<Ui::RpWidget> CreatePlaylistPage(
		QWidget *parent,
		const Context &context,
		uint64 playlistId) {
	auto page = MakeScrollPage(parent);
	const auto content = page.content;
	const auto session = context.session;
	const auto account = AccountOf(session);
	const auto show = context.show;
	AddSkipTo(content, st::hoursgramMusicPagePadding.top());
	const auto header = content->add(
		object_ptr<PageHeader>(content, QString(), QString(), true),
		PageMargins());
	AddSkipTo(content, st::hoursgramMusicHeaderButtonsSkip);

	const auto buttons = content->add(
		object_ptr<Ui::FixedHeightWidget>(
			content,
			st::hoursgramMusicActionHeight),
		PageMargins());
	const auto play = Ui::CreateChild<Ui::RoundButton>(
		buttons,
		rpl::single(Tr("Play", "Слушать")),
		st::hoursgramMusicAction);
	const auto shuffle = Ui::CreateChild<Ui::RoundButton>(
		buttons,
		rpl::single(Tr("Shuffle", "Перемешать")),
		st::hoursgramMusicActionSecondary);
	const auto rename = Ui::CreateChild<Ui::RoundButton>(
		buttons,
		rpl::single(Tr("Rename", "Переименовать")),
		st::hoursgramMusicActionSecondary);
	const auto remove = Ui::CreateChild<Ui::RoundButton>(
		buttons,
		rpl::single(Tr("Delete", "Удалить")),
		st::hoursgramMusicActionSecondary);
	const auto all = std::vector<Ui::RoundButton*>{
		play,
		shuffle,
		rename,
		remove,
	};
	TintButton(play, true);
	TintButton(shuffle, false);
	TintButton(rename, false);
	TintButton(remove, false);
	for (const auto button : all) {
		button->show();
	}
	rpl::combine(
		play->widthValue(),
		shuffle->widthValue(),
		rename->widthValue(),
		remove->widthValue()
	) | rpl::on_next([=](int, int, int, int) {
		auto left = 0;
		for (const auto button : all) {
			button->moveToLeft(left, 0, buttons->width());
			left += button->width() + st::hoursgramMusicActionSkip;
		}
	}, buttons->lifetime());

	AddSkipTo(content, st::hoursgramMusicSectionSkip);
	const auto body = content->add(object_ptr<Ui::VerticalLayout>(content));

	struct State {
		std::vector<QueueTrack> tracks;
		base::flat_set<FullMsgId> requested;
		base::Timer rebuildTimer;
		Fn<void()> rebuild;
		int missing = 0;
		int pendingRequests = 0;
	};
	const auto state = body->lifetime().make_state<State>();
	state->rebuildTimer.setCallback([=] {
		if (state->rebuild) {
			state->rebuild();
		}
	});

	state->rebuild = [=] {
		const auto playlist = Playlists::Instance().playlist(
			account,
			playlistId);
		if (!playlist) {
			context.open(Section::Home, 0);
			return;
		}
		header->setTexts(
			playlist->title,
			playlist->tracks.empty()
				? tr::hoursgram_PlaylistNoTracks(tr::now)
				: tr::hoursgram_PlaylistTracks(
					tr::now,
					lt_count,
					int(playlist->tracks.size())));
		body->clear();
		state->tracks.clear();
		state->missing = 0;
		for (const auto &track : playlist->tracks) {
			if (track.isExternal()) {
				if (track.externalSource == u"soundcloud"_q && !track.externalId.isEmpty()) {
					ScTrack sc;
					sc.id = track.externalId;
					sc.title = track.title;
					sc.artist = track.performer;
					sc.artworkUrl = track.artworkUrl.isEmpty() ? playlist->artworkUrl : track.artworkUrl;
					sc.durationMs = track.durationMs;
					state->tracks.push_back(FromSoundCloud(sc));
				} else {
					ChartTrack ch;
					ch.title = track.title;
					ch.artist = track.performer;
					ch.artworkUrl = track.artworkUrl.isEmpty() ? playlist->artworkUrl : track.artworkUrl;
					state->tracks.push_back(FromChart(ch));
				}
				continue;
			}
			const auto audio = ResolvePlaylistTrack(session, track);
			if (audio) {
				state->tracks.push_back(FromAudio(audio));
				continue;
			}
			if (!track.peerId || track.msgId.bare <= 0) {
				continue;
			}
			++state->missing;
			const auto id = FullMsgId(track.peerId, track.msgId);
			if (state->requested.emplace(id).second) {
				const auto peer = session->data().peer(track.peerId);
				++state->pendingRequests;
				session->api().requestMessageData(
					peer,
					track.msgId,
					crl::guard(body, [=] {
						state->pendingRequests = std::max(0, state->pendingRequests - 1);
						if (!state->rebuildTimer.isActive()) {
							state->rebuildTimer.callOnce(80);
						}
					}));
			}
		}
		if (state->tracks.empty()) {
			AddEmptyText(body, state->pendingRequests > 0
				? Tr(
					"Loading the tracks of this playlist...",
					"Загружаем треки плейлиста...")
				: Tr(
					"This playlist is empty. Add songs to it with the "
					"\xE2\x8B\xAF button of any track.",
					"Плейлист пока пуст. Добавляйте треки кнопкой "
					"\xE2\x8B\xAF у любого трека."));
		} else {
			FillTracks(body, context, state->tracks, playlistId, true);
		}
		AddSkipTo(body, st::hoursgramMusicPagePadding.bottom());
	};
	state->rebuild();

	Playlists::Instance().changes() | rpl::on_next([=] {
		state->rebuild();
	}, body->lifetime());

	play->setClickedCallback([=] {
		ActivateTrack(session, state->tracks, 0);
	});
	shuffle->setClickedCallback([=] {
		if (state->tracks.empty()) {
			return;
		}
		auto tracks = state->tracks;
		for (auto i = int(tracks.size()) - 1; i > 0; --i) {
			std::swap(tracks[i], tracks[base::RandomIndex(i + 1)]);
		}
		Queue::Instance().start(session, std::move(tracks), 0);
	});
	rename->setClickedCallback([=] {
		const auto playlist = Playlists::Instance().playlist(
			account,
			playlistId);
		if (!playlist) {
			return;
		}
		PromptPlaylistName(
			show,
			tr::hoursgram_PlaylistRename(),
			playlist->title,
			[=](QString name) {
				Playlists::Instance().rename(account, playlistId, name);
			});
	});
	remove->setClickedCallback([=] {
		ConfirmDeletePlaylist(show, session, playlistId);
	});
	return std::move(page.widget);
}

// The page of the track in play: a big cover that breathes with the
// playback on the left, the lyrics filling the rest.
[[nodiscard]] object_ptr<Ui::RpWidget> CreateNowPlayingPage(
		QWidget *parent,
		const Context &context) {
	auto result = object_ptr<Ui::RpWidget>(parent);
	const auto raw = result.data();
	const auto session = context.session;
	const auto show = context.show;

	struct State {
		explicit State(Fn<void()> repaint) : artwork(std::move(repaint), true) {
		}

		Artwork artwork;
		Ui::Animations::Simple breathe;
		DocumentId lyricsFor = 0;
		QString lastCustomLyrics;
		uint64 lyricsGeneration = 0;
		crl::time durationMs = 0;
		bool playing = false;
	};
	const auto cover = Ui::CreateChild<Ui::AbstractButton>(raw);
	cover->setCursor(style::cur_pointer);
	cover->events() | rpl::on_next([=](not_null<QEvent*> e) {
		const auto t = e->type();
		if (t == QEvent::Enter || t == QEvent::Leave) {
			cover->update();
		}
	}, cover->lifetime());
	const auto state = raw->lifetime().make_state<State>([=] {
		cover->update();
	});
	const auto title = Ui::CreateChild<Ui::FlatLabel>(
		raw,
		st::hoursgramMusicNowTitle);
	const auto performer = Ui::CreateChild<Ui::FlatLabel>(
		raw,
		st::hoursgramMusicNowPerformer);
	const auto add = Ui::CreateChild<Ui::RoundButton>(
		raw,
		rpl::single(Tr("Add to playlist", "В плейлист")),
		st::hoursgramMusicAction);
	const auto attach = Ui::CreateChild<Ui::RoundButton>(
		raw,
		rpl::single(Tr("Cover & Lyrics", "Обложка и текст")),
		st::hoursgramMusicActionSecondary);
	const auto karaoke = Ui::CreateChild<Ui::RoundButton>(
		raw,
		rpl::single(Tr("Karaoke", "Караоке")),
		st::hoursgramMusicActionSecondary);
	const auto playerLook = Ui::CreateChild<Ui::RoundButton>(
		raw,
		rpl::single(Tr("Player look", "Фон и вид")),
		st::hoursgramMusicActionSecondary);
	const auto controller = context.controller;
	karaoke->setClickedCallback([=] {
		ToggleKaraoke(controller);
	});
	playerLook->setClickedCallback([=] {
		ShowPlayerSettingsBox(show, raw);
	});
	TintButton(add, true);
	TintButton(attach, false);
	TintButton(karaoke, false);
	TintButton(playerLook, false);
	const auto lyrics = Ui::CreateChild<LyricsView>(raw);
	for (const auto widget : std::initializer_list<QWidget*>{
			cover,
			title,
			performer,
			add,
			attach,
			karaoke,
			playerLook,
			lyrics }) {
		widget->show();
	}

	cover->paintRequest() | rpl::on_next([=] {
		auto p = QPainter(cover);
		auto hq = PainterHighQualityEnabler(p);
		const auto scale = 0.92 + 0.08 * state->breathe.value(
			state->playing ? 1. : 0.);
		const auto full = cover->width();
		const auto size = int(base::SafeRound(full * scale));
		const auto rect = QRect(
			(full - size) / 2,
			(full - size) / 2,
			size,
			size);
		if (PlayerCustomization::Instance().settings().showCoverGlow) {
			auto glow = AccentColor();
			glow.setAlphaF(0.16 * scale);
			p.setPen(Qt::NoPen);
			p.setBrush(glow);
			const auto spread = st::hoursgramMusicGap;
			p.drawRoundedRect(
				rect.translated(0, spread),
				st::hoursgramMusicNowCoverRadius,
				st::hoursgramMusicNowCoverRadius);
		}
		state->artwork.paint(
			p,
			rect,
			st::hoursgramMusicNowCoverRadius,
			st::hoursgramPlayerCoverIcon,
			st::windowBgOver->c);
		if (cover->isOver() && Player()->current(kType).audio()) {
			const auto pillH = 30;
			const auto pillText = Tr("Change cover / video", "Обложка / видео");
			const auto pillW = std::min(
				rect.width() - 24,
				st::semiboldFont->width(pillText) + 26);
			const auto pill = QRect(
				rect.x() + (rect.width() - pillW) / 2,
				rect.y() + rect.height() - pillH - 12,
				pillW,
				pillH);
			p.setPen(QPen(QColor(255, 255, 255, 50), 1.));
			p.setBrush(QColor(14, 15, 20, 205));
			p.drawRoundedRect(pill, pillH / 2., pillH / 2.);
			p.setPen(QColor(255, 255, 255, 240));
			p.setFont(st::semiboldFont);
			p.drawText(pill, Qt::AlignCenter, pillText);
		}
	}, cover->lifetime());

	const auto relayoutNow = [=](QSize size) {
		const auto padding = st::hoursgramMusicPagePadding;
		const auto colGap = 28;
		const auto row1W = add->width()
			+ st::hoursgramMusicActionSkip
			+ attach->width();
		const auto row2W = karaoke->width()
			+ st::hoursgramMusicActionSkip
			+ playerLook->width();
		const auto maxBtnRowW = std::max(row1W, row2W);
		const auto leftWidth = std::clamp(
			std::max(st::hoursgramMusicNowLeftWidth, maxBtnRowW),
			260,
			std::max(size.width() * 44 / 100, 260));
		const auto maxCoverByHeight = std::clamp(size.height() - 260, 128, st::hoursgramMusicNowCover);
		const auto coverSize = std::min({
			st::hoursgramMusicNowCover,
			maxCoverByHeight,
			std::max(leftWidth - 24, 140),
		});
		const auto leftX = padding.left() + 12;
		const auto colCenter = leftX + leftWidth / 2;

		title->resizeToWidth(leftWidth - 16);
		performer->resizeToWidth(leftWidth - 16);
		const auto btnBlockH = st::hoursgramMusicSectionSkip
			+ (add->isHidden()
				? playerLook->height()
				: (add->height() + st::hoursgramMusicActionSkip + karaoke->height()));
		const auto totalLeftH = coverSize
			+ 20
			+ title->height()
			+ st::hoursgramPlayerPerformerSkip
			+ performer->height()
			+ btnBlockH;
		auto top = std::max(padding.top(), (size.height() - totalLeftH) / 2);

		cover->setGeometry(colCenter - coverSize / 2, top, coverSize, coverSize);
		top += coverSize + 20;
		title->moveToLeft(colCenter - title->width() / 2, top);
		top += title->height() + st::hoursgramPlayerPerformerSkip;
		performer->moveToLeft(colCenter - performer->width() / 2, top);
		top += performer->height() + st::hoursgramMusicSectionSkip;

		if (add->isHidden()) {
			playerLook->moveToLeft(colCenter - playerLook->width() / 2, top);
		} else {
			const auto row1Left = colCenter - row1W / 2;
			add->moveToLeft(row1Left, top);
			attach->moveToLeft(
				row1Left + add->width() + st::hoursgramMusicActionSkip,
				top);
			const auto row2Top = top + add->height() + st::hoursgramMusicActionSkip;
			const auto row2Left = colCenter - row2W / 2;
			karaoke->moveToLeft(row2Left, row2Top);
			playerLook->moveToLeft(
				row2Left + karaoke->width() + st::hoursgramMusicActionSkip,
				row2Top);
		}

		const auto lyricsLeft = leftX + leftWidth + colGap;
		const auto lyricsWidth = std::max(
			size.width() - lyricsLeft - padding.right(),
			1);
		lyrics->setGeometry(lyricsLeft, 0, lyricsWidth, size.height());
	};
	raw->sizeValue() | rpl::on_next(relayoutNow, raw->lifetime());

	lyrics->setSeekCallback([=](crl::time at) {
		if (state->durationMs > 0) {
			Player()->startSeeking(kType);
			Player()->finishSeeking(
				kType,
				std::clamp(float64(at) / state->durationMs, 0., 1.));
		}
	});

	const auto reloadLyrics = [=](DocumentData *document) {
		state->lyricsFor = document ? document->id : DocumentId();
		const auto generation = ++state->lyricsGeneration;
		auto loaded = Lyrics();
		state->lastCustomLyrics.clear();
		if (document) {
			const auto custom = PlayerCustomization::Instance().trackCustom(
				document,
				TrackPerformer(document),
				TrackTitle(document));
			state->lastCustomLyrics = custom.customLyrics;
			if (!custom.customLyrics.trimmed().isEmpty()) {
				loaded = ParseLyrics(custom.customLyrics);
			}
			if (loaded.empty()) {
				loaded = LoadLyrics(document);
			}
		}
		const auto found = !loaded.empty();
		lyrics->setLyrics(std::move(loaded));
		if (!document) {
			lyrics->setPlaceholder(Tr(
				"Lyrics of the track that plays show up here.",
				"Здесь появится текст трека, который играет."));
			return;
		} else if (found) {
			return;
		}
		lyrics->setPlaceholder(Tr(
			"Looking for the lyrics...",
			"Ищем текст песни..."));
		const auto id = document->id;
		SearchLyricsOnline(document, crl::guard(raw, [=](Lyrics result) {
			if (state->lyricsFor == id) {
				lyrics->setLyrics(std::move(result));
			}
		}));
		base::call_delayed(kLyricsWaitOnline, raw, [=] {
			if (state->lyricsGeneration == generation) {
				lyrics->setPlaceholder(Tr(
					"No lyrics found for this track. "
					"Click «Cover & Lyrics» to paste or import lyrics.",
					"Текст для этого трека не нашёлся. "
					"Нажмите «Обложка и текст», чтобы вставить или загрузить свой."));
			}
		});
	};

	const auto openTrackCustomize = [=] {
		const auto audio = Player()->current(kType);
		if (!audio.audio()) {
			return;
		}
		const auto existing = lyrics->lyrics().empty()
			? QString()
			: SerializeLyrics(lyrics->lyrics());
		ShowTrackCustomizeBox(
			show,
			raw,
			FromPlaying(audio),
			existing,
			crl::guard(raw, [=] {
				state->lyricsFor = 0;
				reloadLyrics(Player()->current(kType).audio());
				cover->update();
			}));
	};

	const auto updateTrack = [=] {
		const auto audio = Player()->current(kType);
		const auto document = audio.audio();
		add->setVisible(document != nullptr);
		attach->setVisible(document != nullptr);
		karaoke->setVisible(document != nullptr);
		playerLook->setVisible(true);
		if (!document) {
			title->setText(Tr("Nothing is playing", "Ничего не играет"));
			performer->setText(Tr(
				"Pick a song in the fresh wave or find one in search.",
				"Выберите трек в свежей волне или найдите в поиске."));
			state->artwork.clear();
			if (state->lyricsFor) {
				reloadLyrics(nullptr);
			} else {
				lyrics->setPlaceholder(Tr(
					"Lyrics of the track that plays show up here.",
					"Здесь появится текст трека, который играет."));
			}
			if (!raw->size().isEmpty()) {
				relayoutNow(raw->size());
			}
			return;
		}
		title->setText(TrackTitle(document));
		performer->setText(TrackPerformer(document));
		state->artwork.setTrack(FromPlaying(audio));
		if (state->lyricsFor != document->id) {
			reloadLyrics(document);
		}
		if (!raw->size().isEmpty()) {
			relayoutNow(raw->size());
		}
	};
	const auto updateState = [=](const Media::Player::TrackState &track) {
		const auto frequency = track.frequency
			? track.frequency
			: Media::Player::kDefaultFrequency;
		state->durationMs = (track.length * 1000LL) / frequency;
		lyrics->setDuration(state->durationMs);
		lyrics->setPosition((track.position * 1000LL) / frequency);
		const auto playing = Media::Player::ShowPauseIcon(track.state);
		if (state->playing != playing) {
			state->playing = playing;
			state->breathe.start(
				[=] { cover->update(); },
				playing ? 0. : 1.,
				playing ? 1. : 0.,
				kCoverDuration,
				anim::easeOutCubic);
		}
	};

	add->setClickedCallback([=] {
		const auto audio = Player()->current(kType);
		if (audio.audio()) {
			ShowAddToPlaylist(show, session, audio);
		}
	});
	cover->setClickedCallback(openTrackCustomize);
	attach->setClickedCallback(openTrackCustomize);
	PlayerCustomization::Instance().changes(
	) | rpl::on_next([=] {
		cover->update();
		if (const auto doc = Player()->current(kType).audio()) {
			const auto custom = PlayerCustomization::Instance().trackCustom(
				doc,
				TrackPerformer(doc),
				TrackTitle(doc));
			if (state->lyricsFor != doc->id
				|| state->lastCustomLyrics != custom.customLyrics) {
				state->lyricsFor = 0;
				reloadLyrics(doc);
			}
		}
	}, raw->lifetime());

	Player()->updatedNotifier(
	) | rpl::filter([](const Media::Player::TrackState &track) {
		return (track.id.type() == kType);
	}) | rpl::on_next([=](const Media::Player::TrackState &track) {
		updateTrack();
		updateState(track);
	}, raw->lifetime());
	Player()->trackChanged(
	) | rpl::filter([](AudioMsgId::Type type) {
		return (type == kType);
	}) | rpl::on_next([=] {
		updateTrack();
	}, raw->lifetime());

	updateTrack();
	updateState(Player()->getState(kType));
	return result;
}

class MusicWindow final : public base::has_weak_ptr {
public:
	explicit MusicWindow(not_null<Window::SessionController*> controller);

	[[nodiscard]] Window::SessionController *controller() const {
		return _controller;
	}
	void showSection(Section section, uint64 playlistId);
	void showAlbum(Album album);
	void showCurrent();
	void activate();

	[[nodiscard]] rpl::producer<> closed() const {
		return _closed.events();
	}
	void close();

private:
	void setupHost();
	void setupHeader();
	void setupBody();
	void layoutHeader();
	void searchChanged();
	void showTrackMenu(QueueTrack track, uint64 playlistId);
	void showPlaylistMenu(uint64 playlistId, QPoint position);
	void createPlaylist();
	[[nodiscard]] Context context();
	[[nodiscard]] object_ptr<Ui::RpWidget> createPage(
		Section section,
		uint64 playlistId);

	const not_null<Window::SessionController*> _controller;
	const not_null<Main::Session*> _session;
	base::unique_qptr<Ui::RpWidget> _host;
	std::shared_ptr<Ui::Show> _show;
	Ui::IconButton *_back = nullptr;
	Logo *_logo = nullptr;
	SearchPill *_search = nullptr;
	Ui::RoundButton *_lookBtn = nullptr;
	Ui::RpWidget *_side = nullptr;
	SideMenu *_menu = nullptr;
	PageStack *_pages = nullptr;
	PlayerBar *_bar = nullptr;
	base::unique_qptr<Ui::PopupMenu> _popup;
	base::Timer _searchTimer;
	Section _section = Section::Home;
	uint64 _playlistId = 0;
	bool _shown = false;
	QString _query;
	rpl::event_stream<> _closed;

};

// The music opens in the main window, over the chat list and the chat,
// while the folders stay at the side: going back, Escape, another folder or
// a chat that opens close it.
MusicWindow::MusicWindow(not_null<Window::SessionController*> controller)
: _controller(controller)
, _session(&controller->session())
, _host(base::make_unique_q<Ui::RpWidget>(
	controller->content()->parentWidget()))
, _searchTimer([=] { searchChanged(); }) {
	_show = controller->uiShow();

	setupHost();
	setupHeader();
	setupBody();

	Queue::Instance().notFound() | rpl::on_next([=](const ChartTrack &track) {
		_show->showToast(Tr(
			"Could not find \xC2\xAB%1\xC2\xBB in Telegram, skipping.",
			"\xC2\xAB%1\xC2\xBB не нашёлся в Telegram, пропускаем.").arg(
				track.artist + u" — "_q + track.title));
	}, _host->lifetime());
}

void MusicWindow::setupHost() {
	const auto host = _host.get();
	const auto content = _controller->content();
	content->geometryValue() | rpl::on_next([=](QRect geometry) {
		host->setGeometry(geometry);
	}, host->lifetime());
	// With Graphite the music lies over the client as frosted glass: the
	// video behind the chats plays on under it, without a video it is a
	// blurred picture of the chats taken when the music opens.
	struct Backdrop {
		QImage blurred;
		base::Timer regrab;
		crl::time lastVideoFrame = 0;
		QString customMediaPath;
		std::unique_ptr<HoursGram::Customization::MediaLoop> customMedia;
		rpl::lifetime customMediaUpdates;
		QImage customPrepared;
		QSize customPreparedSize;
		int customPreparedBlur = -1;
	};
	const auto backdrop = host->lifetime().make_state<Backdrop>();
	const auto syncCustomBg = [=] {
		const auto s = PlayerCustomization::Instance().settings();
		const auto wantPath = (s.bgMode == PlayerBgMode::Media)
			? s.bgMediaPath
			: QString();
		if (backdrop->customMediaPath == wantPath) {
			backdrop->customPrepared = QImage();
			backdrop->customPreparedBlur = -1;
			host->update();
			return;
		}
		backdrop->customMediaUpdates.destroy();
		backdrop->customMedia = nullptr;
		backdrop->customMediaPath = wantPath;
		backdrop->customPrepared = QImage();
		backdrop->customPreparedBlur = -1;
		if (!wantPath.isEmpty()) {
			auto loop = std::make_unique<HoursGram::Customization::MediaLoop>(
				wantPath);
			if (loop->valid()) {
				backdrop->customMedia = std::move(loop);
				backdrop->customMedia->updates() | rpl::on_next([=] {
					const auto now = crl::now();
					if (host->isVisible()
						&& now - backdrop->lastVideoFrame >= 40) {
						backdrop->lastVideoFrame = now;
						backdrop->customPrepared = QImage();
						host->update();
					}
				}, backdrop->customMediaUpdates);
			}
		}
		host->update();
	};
	PlayerCustomization::Instance().changes(
	) | rpl::on_next([=] {
		syncCustomBg();
	}, host->lifetime());
	syncCustomBg();
	const auto grab = [=] {
		backdrop->blurred = QImage();
		auto &frost = GlassFrost();
		frost.host = host;
		frost.image = QImage();
		frost.veil = 120;
		if (!Glass()
			|| HoursGram::Customization::HasVideoBackground()
			|| PlayerCustomization::Instance().settings().bgMode != PlayerBgMode::Adaptive) {
			return;
		}
		const auto source = _controller->content();
		if (source->width() <= 0 || source->height() <= 0) {
			return;
		}
		// The page: half the size and a light blur, the chats behind are
		// still guessed. The panels: a quarter of that and a strong blur.
		const auto factor = 2;
		auto image = Ui::GrabWidget(source).toImage().scaled(
			std::max(source->width() / factor, 1),
			std::max(source->height() / factor, 1),
			Qt::IgnoreAspectRatio,
			Qt::SmoothTransformation);
		auto small = image.scaled(
			std::max(image.width() / 4, 1),
			std::max(image.height() / 4, 1),
			Qt::IgnoreAspectRatio,
			Qt::SmoothTransformation);
		if (HoursGram::Rust::BlurInPlace(image, 4)) {
			backdrop->blurred = std::move(image);
		} else {
			backdrop->blurred = Images::BlurLargeImage(std::move(image), 4);
		}
		if (HoursGram::Rust::BlurInPlace(small, 6)) {
			frost.image = std::move(small);
		} else {
			frost.image = Images::BlurLargeImage(std::move(small), 6);
		}
		host->update();
	};
	backdrop->regrab.setCallback(grab);
	host->shownValue() | rpl::filter(rpl::mappers::_1) | rpl::on_next([=] {
		backdrop->regrab.callOnce(1);
	}, host->lifetime());
	host->sizeValue() | rpl::skip(1) | rpl::on_next([=] {
		backdrop->regrab.callOnce(300);
	}, host->lifetime());
	HoursGram::Customization::VideoBackgroundRepaints(
	) | rpl::on_next([=] {
		// The whole page repaints with every frame, a few frames a second
		// are enough for a picture this blurred.
		const auto now = crl::now();
		if (Glass()
			&& PlayerCustomization::Instance().settings().bgMode == PlayerBgMode::Adaptive
			&& host->isVisible()
			&& now - backdrop->lastVideoFrame >= 80) {
			backdrop->lastVideoFrame = now;
			host->update();
		}
	}, host->lifetime());
	host->paintRequest() | rpl::on_next([=](QRect clip) {
		auto p = QPainter(host);
		const auto look = PlayerCustomization::Instance().settings();
		if (look.bgMode == PlayerBgMode::Solid) {
			const auto solid = QColor(look.bgColor).isValid()
				? QColor(look.bgColor)
				: PageColor();
			p.fillRect(clip, solid);
			auto tint = Tint().shown;
			if (tint.alpha() > 0) {
				tint.setAlpha(24);
				p.fillRect(clip, tint);
			}
			return;
		}
		if (look.bgMode == PlayerBgMode::Media
			&& backdrop->customMedia
			&& !backdrop->customMedia->frame().isNull()) {
			const auto &rawFrame = backdrop->customMedia->frame();
			const auto needRebuild = backdrop->customPrepared.isNull()
				|| backdrop->customPreparedSize != host->size()
				|| backdrop->customPreparedBlur != look.bgBlur;
			if (needRebuild && !host->size().isEmpty()) {
				auto img = rawFrame;
				if (look.bgBlur > 0) {
					auto down = img.scaled(
						std::max(host->width() / 2, 1),
						std::max(host->height() / 2, 1),
						Qt::KeepAspectRatioByExpanding,
						Qt::SmoothTransformation);
					const auto r = std::max(1, look.bgBlur / 2);
					if (HoursGram::Rust::BlurInPlace(down, r)) {
						img = std::move(down);
					} else {
						img = Images::BlurLargeImage(std::move(down), r);
					}
				}
				backdrop->customPrepared = std::move(img);
				backdrop->customPreparedSize = host->size();
				backdrop->customPreparedBlur = look.bgBlur;
			}
			const auto &frame = backdrop->customPrepared.isNull()
				? rawFrame
				: backdrop->customPrepared;
			const auto fw = float64(frame.width());
			const auto fh = float64(frame.height());
			const auto hw = float64(host->width());
			const auto hh = float64(host->height());
			if (fw > 0. && fh > 0.) {
				const auto scale = std::max(hw / fw, hh / fh);
				const auto dw = fw * scale;
				const auto dh = fh * scale;
				p.setRenderHint(QPainter::SmoothPixmapTransform);
				p.drawImage(
					QRectF((hw - dw) * 0.5, (hh - dh) * 0.5, dw, dh),
					frame);
			}
			const auto dimAlpha = std::clamp(look.bgDim * 255 / 100, 0, 230);
			if (dimAlpha > 0) {
				p.fillRect(clip, QColor(8, 8, 12, dimAlpha));
			}
			GlassFrost().veil = std::max(80, dimAlpha);
			return;
		}
		if (!Glass()) {
			p.fillRect(clip, PageColor());
			return;
		}
		const auto painted = HoursGram::Customization::PaintVideoBackground(
			p,
			host->size(),
			clip);
		if (!painted) {
			if (!backdrop->blurred.isNull()) {
				p.setRenderHint(QPainter::SmoothPixmapTransform);
				p.drawImage(host->rect(), backdrop->blurred);
			} else {
				p.fillRect(clip, PageColor());
			}
		}
		// A dark veil keeps the text readable, the cover adds its color.
		const auto veil = std::clamp(look.bgDim * 255 / 100, 30, 220);
		GlassFrost().veil = veil;
		p.fillRect(clip, QColor(8, 8, 10, veil));
		auto tint = Tint().shown;
		if (tint.alpha() > 0) {
			tint.setAlpha(36);
			p.fillRect(clip, tint);
		}
	}, host->lifetime());
	Tint().changes.events() | rpl::on_next([=] {
		host->update();
	}, host->lifetime());

	base::install_event_filter(host, qApp, [=](not_null<QEvent*> e) {
		if (e->type() != QEvent::KeyPress
			|| !host->isVisible()
			|| !host->window()->isActiveWindow()
			|| _controller->isLayerShown()
			|| QApplication::activePopupWidget()) {
			return base::EventFilterResult::Continue;
		}
		const auto key = static_cast<QKeyEvent*>(e.get())->key();
		if (key != Qt::Key_Escape) {
			return base::EventFilterResult::Continue;
		}
		const auto field = _search->field();
		if (field->hasFocus() && !field->getLastText().isEmpty()) {
			return base::EventFilterResult::Continue;
		}
		crl::on_main(host, [=] { close(); });
		return base::EventFilterResult::Cancel;
	});

	_controller->activeChatsFilter(
	) | rpl::skip(1) | rpl::on_next([=] {
		crl::on_main(host, [=] { close(); });
	}, host->lifetime());
	_controller->activeChatChanges(
	) | rpl::on_next([=](Dialogs::Key key) {
		if (key) {
			crl::on_main(host, [=] { close(); });
		}
	}, host->lifetime());
}

void MusicWindow::close() {
	if (_host) {
		_host->hide();
	}
	_closed.fire({});
}

void MusicWindow::setupHeader() {
	_back = Ui::CreateChild<Ui::IconButton>(
		_host.get(),
		st::hoursgramMusicBack);
	_back->setToolTip(Tr("Back to chats", "Назад к чатам"));
	_back->setClickedCallback([=] { close(); });
	_logo = Ui::CreateChild<Logo>(_host.get());
	_search = Ui::CreateChild<SearchPill>(_host.get());
	_lookBtn = Ui::CreateChild<Ui::RoundButton>(
		_host.get(),
		rpl::single(Tr("Player look", "Фон и вид")),
		st::hoursgramMusicActionSecondary);
	_lookBtn->setClickedCallback([=] {
		ShowPlayerSettingsBox(_show, _host.get());
	});
	TintButton(_lookBtn, false);
	_back->show();
	_logo->show();
	_search->show();
	_lookBtn->show();

	_host->sizeValue() | rpl::on_next([=](QSize) {
		layoutHeader();
	}, _logo->lifetime());

	const auto field = _search->field();
	field->changes() | rpl::on_next([=] {
		_searchTimer.callOnce(kSearchDelay);
	}, field->lifetime());
	field->submits() | rpl::on_next([=] {
		_searchTimer.cancel();
		searchChanged();
	}, field->lifetime());
	field->cancelled() | rpl::on_next([=] {
		field->clear();
	}, field->lifetime());
}

void MusicWindow::layoutHeader() {
	const auto width = _host->width();
	const auto height = st::hoursgramMusicHeaderHeight;
	const auto gap = st::hoursgramMusicGap;
	_back->moveToLeft(gap, (height - _back->height()) / 2);
	const auto logoLeft = gap + _back->width() + gap;
	_logo->moveToLeft(logoLeft, (height - _logo->height()) / 2);
	const auto left = std::max(
		st::hoursgramMusicSideWidth,
		logoLeft + _logo->width() + gap * 2);
	const auto lookRight = width - gap;
	const auto lookLeft = lookRight - _lookBtn->width();
	_lookBtn->moveToLeft(lookLeft, (height - _lookBtn->height()) / 2);
	const auto right = std::min(
		width - st::hoursgramMusicSearchRight,
		lookLeft - gap);
	_search->setGeometry(
		left,
		(height - st::hoursgramMusicSearchHeight) / 2,
		std::max(right - left, 0),
		st::hoursgramMusicSearchHeight);
}

void MusicWindow::setupBody() {
	const auto body = Ui::CreateChild<Ui::RpWidget>(_host.get());
	body->show();
	_host->sizeValue() | rpl::on_next([=](QSize size) {
		const auto top = st::hoursgramMusicHeaderHeight;
		body->setGeometry(0, top, size.width(), size.height() - top);
	}, body->lifetime());

	_side = Ui::CreateChild<Ui::RpWidget>(body);
	const auto sideScroll = Ui::CreateChild<Ui::ScrollArea>(
		_side,
		st::defaultScrollArea);
	_menu = sideScroll->setOwnedWidget(
		object_ptr<SideMenu>(sideScroll, _session)).data();
	// With Graphite the pages lie on a panel of glass as well, so the side,
	// the pages and the player are three panels with the same gaps between
	// them and the same corners, and the content of each keeps the same
	// distance from its edges.
	const auto pagesGlass = Ui::CreateChild<Ui::RpWidget>(body);
	pagesGlass->setAttribute(Qt::WA_TransparentForMouseEvents);
	pagesGlass->paintRequest() | rpl::on_next([=] {
		if (!Glass()) {
			return;
		}
		auto p = QPainter(pagesGlass);
		PaintGlass(p, pagesGlass->rect(), st::hoursgramMusicCardRadius);
	}, pagesGlass->lifetime());
	pagesGlass->show();
	_pages = Ui::CreateChild<PageStack>(body);
	_bar = Ui::CreateChild<PlayerBar>(body);
	_side->show();
	sideScroll->show();
	_pages->show();
	_bar->show();

	_side->paintRequest() | rpl::on_next([=] {
		auto p = QPainter(_side);
		auto hq = PainterHighQualityEnabler(p);
		if (Glass()) {
			PaintGlass(p, _side->rect(), st::hoursgramMusicCardRadius);
			return;
		}
		p.setPen(Qt::NoPen);
		p.setBrush(CardColor());
		p.drawRoundedRect(
			_side->rect(),
			st::hoursgramMusicCardRadius,
			st::hoursgramMusicCardRadius);
	}, _side->lifetime());

	body->sizeValue() | rpl::on_next([=](QSize size) {
		const auto gap = st::hoursgramMusicGap;
		const auto barHeight = st::hoursgramMusicBarHeight;
		const auto sideWidth = st::hoursgramMusicSideWidth - gap * 2;
		const auto top = 0;
		const auto bottom = size.height() - gap - barHeight;
		_side->setGeometry(gap, top, sideWidth, bottom - top - gap);
		const auto radius = st::hoursgramMusicCardRadius;
		sideScroll->setGeometry(
			0,
			radius / 2,
			_side->width(),
			_side->height() - radius);
		_menu->resizeToWidth(_side->width());
		_pages->setGeometry(
			gap * 2 + sideWidth,
			top,
			size.width() - sideWidth - gap * 3,
			bottom - top - gap);
		pagesGlass->setGeometry(_pages->geometry());
		_bar->setGeometry(gap, bottom, size.width() - gap * 2, barHeight);
	}, body->lifetime());

	_menu->chosen() | rpl::on_next([=](Choice choice) {
		if (choice.section == Section::Search) {
			_search->field()->setFocusFast();
			if (_query.isEmpty()) {
				_menu->setChosen({ _section, _playlistId });
				return;
			}
		}
		showSection(choice.section, choice.playlistId);
	}, _menu->lifetime());
	_menu->createRequests() | rpl::on_next([=] {
		createPlaylist();
	}, _menu->lifetime());
	_menu->menuRequests(
	) | rpl::on_next([=](std::pair<uint64, QPoint> request) {
		showPlaylistMenu(request.first, request.second);
	}, _menu->lifetime());

	_bar->openRequests() | rpl::on_next([=] {
		showSection(Section::NowPlaying, 0);
	}, _bar->lifetime());
	_bar->addRequests() | rpl::on_next([=] {
		const auto audio = Player()->current(kType);
		if (audio.audio()) {
			ShowAddToPlaylist(_show, _session, audio);
		}
	}, _bar->lifetime());
	_bar->equalizerRequests() | rpl::on_next([=] {
		_show->showBox(Box(EqualizerBox));
	}, _bar->lifetime());
}

Context MusicWindow::context() {
	const auto weak = base::make_weak(this);
	return {
		.controller = _controller,
		.session = _session,
		.show = _show,
		.open = [=](Section section, uint64 playlistId) {
			crl::on_main([=] {
				if (const auto strong = weak.get()) {
					strong->showSection(section, playlistId);
				}
			});
		},
		.trackMenu = [=](QueueTrack track, uint64 playlistId) {
			if (const auto strong = weak.get()) {
				strong->showTrackMenu(std::move(track), playlistId);
			}
		},
		.openAlbum = [=](Album album) {
			crl::on_main([=] {
				if (const auto strong = weak.get()) {
					strong->showAlbum(album);
				}
			});
		},
		.back = [=] {
			crl::on_main([=] {
				if (const auto strong = weak.get()) {
					strong->showCurrent();
				}
			});
		},
	};
}

void MusicWindow::showAlbum(Album album) {
	_pages->showPage(CreateAlbumPage(_pages, context(), std::move(album)), 1);
}

// Back from an album to the page it was opened from.
void MusicWindow::showCurrent() {
	_pages->showPage(createPage(_section, _playlistId), -1);
}

void MusicWindow::searchChanged() {
	const auto query = _search->field()->getLastText().trimmed();
	if (query == _query) {
		return;
	}
	_query = query;
	if (_query.isEmpty()) {
		if (_section == Section::Search) {
			showSection(Section::Home, 0);
		}
		return;
	}
	showSection(Section::Search, 0);
}

void MusicWindow::showSection(Section section, uint64 playlistId) {
	if (section != Section::Playlist) {
		playlistId = 0;
	}
	const auto same = _shown
		&& (_section == section)
		&& (_playlistId == playlistId);
	if (same && section != Section::Search) {
		return;
	}
	const auto direction = _shown
		? ((SectionOrder(section, playlistId)
			< SectionOrder(_section, _playlistId)) ? -1 : 1)
		: 0;
	_section = section;
	_playlistId = playlistId;
	_shown = true;
	_menu->setChosen({ section, playlistId });
	_pages->showPage(createPage(section, playlistId), direction);
}

object_ptr<Ui::RpWidget> MusicWindow::createPage(
		Section section,
		uint64 playlistId) {
	const auto context = this->context();
	const auto session = _session;
	switch (section) {
	case Section::Home:
		return CreateHomePage(_pages, context);
	case Section::Search:
		return CreateSearchPage(_pages, context, _query);
	case Section::Saved:
		return CreateListPage(
			_pages,
			context,
			Tr("My music", "Моя музыка"),
			QString(),
			[=](Fn<void(std::vector<AudioMsgId>)> done) {
				LoadSavedMusic(session, std::move(done));
			},
			Tr(
				"Music from your Saved Messages shows up here. "
				"Forward any track there to keep it.",
				"Здесь будет музыка из «Избранного». "
				"Перешлите туда любой трек, чтобы он сохранился."));
	case Section::NowPlaying:
		return CreateNowPlayingPage(_pages, context);
	case Section::Playlist:
		return CreatePlaylistPage(_pages, context, playlistId);
	}
	return CreateHomePage(_pages, context);
}

void MusicWindow::createPlaylist() {
	const auto account = AccountOf(_session);
	const auto weak = base::make_weak(this);
	PromptPlaylistName(
		_show,
		tr::hoursgram_PlaylistNew(),
		QString(),
		[=](QString name) {
			const auto id = Playlists::Instance().create(account, name);
			if (const auto strong = weak.get(); strong && id) {
				strong->showSection(Section::Playlist, id);
			}
		});
}

void MusicWindow::showPlaylistMenu(uint64 playlistId, QPoint position) {
	const auto account = AccountOf(_session);
	_popup = base::make_unique_q<Ui::PopupMenu>(
		_host.get(),
		st::popupMenuWithIcons);
	const auto show = _show;
	const auto session = _session;
	_popup->addAction(
		tr::hoursgram_PlaylistRename(tr::now),
		[=] {
			const auto playlist = Playlists::Instance().playlist(
				account,
				playlistId);
			if (!playlist) {
				return;
			}
			PromptPlaylistName(
				show,
				tr::hoursgram_PlaylistRename(),
				playlist->title,
				[=](QString name) {
					Playlists::Instance().rename(account, playlistId, name);
				});
		},
		&st::menuIconEdit);
	_popup->addAction(
		tr::hoursgram_PlaylistDelete(tr::now),
		[=] {
			ConfirmDeletePlaylist(show, session, playlistId);
		},
		&st::menuIconDelete);
	_popup->popup(position);
}

void MusicWindow::showTrackMenu(QueueTrack track, uint64 playlistId) {
	const auto session = _session;
	const auto show = _show;
	const auto controller = _controller;
	_popup = base::make_unique_q<Ui::PopupMenu>(
		_host.get(),
		st::popupMenuWithIcons);
	const auto withAudio = [=](Fn<void(AudioMsgId)> callback) {
		if (track.resolved()) {
			callback(track.audio);
			return;
		}
		ResolveChartTrack(session, track.chart, [=](AudioMsgId audio) {
			if (audio) {
				callback(audio);
			} else {
				show->showToast(Tr(
					"This song is not found in Telegram yet.",
					"Этот трек пока не нашёлся в Telegram."));
			}
		});
	};
	const auto liked = PersonalWave::Instance().isLiked(
		track.chart.artist,
		track.chart.title);
	_popup->addAction(
		liked
			? Tr("Remove from My Wave likes", "Убрать лайк из «Моей Волны»")
			: Tr("Like for My Wave", "Лайкнуть в «Мою Волну»"),
		[=] {
			PersonalWave::Instance().toggleLike(track);
			show->showToast(liked
				? Tr("Removed from likes", "Убрано из лайков")
				: Tr("Added to My Wave likes", "Добавлено в лайки «Моей Волны»"));
		},
		&st::menuIconFave);
	if (!track.chart.artist.trimmed().isEmpty()) {
		const auto artist = track.chart.artist.trimmed();
		_popup->addAction(
			Tr("Exclude artist from Wave", "Скрыть исполнителя из Волны"),
			[=] {
				PersonalWave::Instance().blockArtist(artist);
				show->showToast(Tr("Excluded from Wave: ", "Исключено из Волны: ") + artist);
			},
			&st::menuIconBlock);
	}
	_popup->addAction(
		Tr("Customize cover, video & lyrics...", "Настроить обложку, видео и текст..."),
		[=] {
			auto currentLrc = QString();
			if (const auto doc = track.audio.audio()) {
				const auto loaded = LoadLyrics(doc);
				if (!loaded.empty()) {
					currentLrc = SerializeLyrics(loaded);
				}
			}
			ShowTrackCustomizeBox(show, _host.get(), track, currentLrc);
		},
		&st::menuIconCustomize);
	_popup->addAction(
		Tr("Player background & settings...", "Фон и настройки плеера..."),
		[=] {
			ShowPlayerSettingsBox(show, _host.get());
		},
		&st::menuIconSettings);
	_popup->addAction(
		tr::hoursgram_AddToPlaylist(tr::now),
		[=] {
			withAudio([=](AudioMsgId audio) {
				ShowAddToPlaylist(show, session, audio);
			});
		},
		&st::menuIconPlaylists);
	_popup->addAction(
		Tr("Download", "Скачать"),
		[=] {
			withAudio([=](AudioMsgId audio) {
				if (const auto document = audio.audio()) {
					DocumentSaveClickHandler::SaveAndTrack(
						audio.contextId(),
						document,
						DocumentSaveClickHandler::Mode::ToNewFile);
				}
			});
		},
		&st::menuIconDownload);
	if (playlistId && track.resolved()) {
		const auto account = AccountOf(session);
		const auto documentId = track.audio.audio()->id;
		_popup->addAction(
			tr::hoursgram_PlaylistRemoveTrack(tr::now),
			[=] {
				Playlists::Instance().removeTrack(
					account,
					playlistId,
					documentId);
			},
			&st::menuIconDelete);
	}
	if (track.resolved()) {
		const auto id = track.audio.contextId();
		_popup->addAction(
			Tr("Show in chat", "Показать в чате"),
			[=] {
				controller->showPeerHistory(
					id.peer,
					Window::SectionShow::Way::Forward,
					id.msg);
			},
			&st::menuIconShowInChat);
	}
	_popup->popup(QCursor::pos());
}

void MusicWindow::activate() {
	_host->show();
	_host->raise();
	layoutHeader();
	_controller->window().activate();
	// Typing must not go to the message field of the chat underneath.
	_search->field()->setFocusFast();
}

// The cover and the line of the lyrics that plays, in a small window over
// everything, like karaoke. It is dragged anywhere and snaps into the
// corner of the screen it is let go near; a double click opens the music.
class Karaoke final : public Ui::RpWidget {
public:
	Karaoke();

	void setOpenCallback(Fn<void()> callback) {
		_open = std::move(callback);
	}

protected:
	void paintEvent(QPaintEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void mouseReleaseEvent(QMouseEvent *e) override;
	void mouseDoubleClickEvent(QMouseEvent *e) override;
	void enterEventHook(QEnterEvent *e) override;
	void leaveEventHook(QEvent *e) override;

private:
	void updateTrack();
	void updatePosition(crl::time position);
	void snapToCorner();
	[[nodiscard]] QRect closeRect() const;

	Artwork _artwork;
	AudioMsgId _audio;
	QString _title;
	Lyrics _lyrics;
	int _line = -1;
	crl::time _position = 0;
	uint64 _generation = 0;
	Fn<void()> _open;
	QPoint _pressOffset;
	bool _pressed = false;
	bool _moved = false;
	bool _over = false;

};

Karaoke::Karaoke()
: RpWidget(nullptr)
, _artwork([=] { update(); }, true) {
	setWindowFlags(Qt::Tool
		| Qt::FramelessWindowHint
		| Qt::WindowStaysOnTopHint
		| Qt::NoDropShadowWindowHint);
	setAttribute(Qt::WA_TranslucentBackground);
	setAttribute(Qt::WA_ShowWithoutActivating);
	setAttribute(Qt::WA_DeleteOnClose);
	setMouseTracking(true);
	setWindowTitle(Tr("Karaoke", "Караоке"));
	resize(st::hoursgramKaraokeSize);

	Player()->trackChanged(
	) | rpl::filter([](AudioMsgId::Type type) {
		return (type == kType);
	}) | rpl::on_next([=] {
		updateTrack();
	}, lifetime());
	Player()->updatedNotifier(
	) | rpl::filter([](const Media::Player::TrackState &track) {
		return (track.id.type() == kType);
	}) | rpl::on_next([=](const Media::Player::TrackState &track) {
		const auto frequency = track.frequency
			? track.frequency
			: Media::Player::kDefaultFrequency;
		updatePosition((track.position * 1000LL) / frequency);
	}, lifetime());
	Tint().changes.events() | rpl::on_next([=] {
		update();
	}, lifetime());
	PlayerCustomization::Instance().changes(
	) | rpl::on_next([=] {
		_title = QString();
		updateTrack();
	}, lifetime());
	updateTrack();
}

void Karaoke::updateTrack() {
	const auto audio = Player()->current(kType);
	if (audio == _audio && !_title.isEmpty()) {
		return;
	}
	_audio = audio;
	_line = -1;
	const auto generation = ++_generation;
	if (const auto document = audio.audio()) {
		_title = TrackPerformer(document) + u" — "_q + TrackTitle(document);
		_artwork.setTrack(FromPlaying(audio));
		_lyrics = Lyrics();
		const auto custom = PlayerCustomization::Instance().trackCustom(
			document,
			TrackPerformer(document),
			TrackTitle(document));
		if (!custom.customLyrics.trimmed().isEmpty()) {
			_lyrics = ParseLyrics(custom.customLyrics);
		}
		if (_lyrics.empty()) {
			_lyrics = LoadLyrics(document);
		}
		if (_lyrics.empty()) {
			SearchLyricsOnline(document, crl::guard(this, [=](Lyrics found) {
				if (_generation == generation) {
					_lyrics = std::move(found);
					update();
				}
			}));
		}
	} else {
		_title = Tr("Nothing is playing", "Ничего не играет");
		_artwork.clear();
		_lyrics = Lyrics();
	}
	update();
}

void Karaoke::updatePosition(crl::time position) {
	_position = position;
	const auto line = _lyrics.lineAt(position);
	if (_line != line) {
		_line = line;
		update();
	} else if (_line >= 0
		&& _line < int(_lyrics.lines.size())
		&& !_lyrics.lines[_line].words.empty()) {
		// The words of the line fill as they are sung.
		update();
	}
}

QRect Karaoke::closeRect() const {
	const auto size = st::hoursgramKaraokeSkip * 2;
	return QRect(width() - size - 6, 6, size, size);
}

void Karaoke::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	auto hq = PainterHighQualityEnabler(p);
	const auto radius = st::hoursgramKaraokeRadius;
	auto bg = Tinted(st::windowBg->c, 0.3);
	bg.setAlpha(240);
	p.setPen(QPen(st::windowBgRipple->c, st::lineWidth));
	p.setBrush(bg);
	p.drawRoundedRect(
		QRectF(rect()).marginsRemoved({ 0.5, 0.5, 0.5, 0.5 }),
		radius,
		radius);

	const auto padding = st::hoursgramKaraokePadding;
	const auto size = st::hoursgramKaraokeCover;
	const auto cover = QRect(
		padding.left(),
		(height() - size) / 2,
		size,
		size);
	_artwork.paint(
		p,
		cover,
		st::hoursgramKaraokeCoverRadius,
		st::hoursgramPlayerCoverIcon,
		st::windowBgOver->c);

	const auto left = cover.x() + size + st::hoursgramKaraokeSkip;
	const auto available = std::max(width() - left - padding.right(), 1);
	const auto &titleFont = st::hoursgramKaraokeTitle;
	const auto &lineFont = st::hoursgramKaraokeLine;
	const auto &nextFont = st::hoursgramKaraokeNext;
	auto current = QString();
	auto next = QString();
	auto sung = -1.;
	const auto &lines = _lyrics.lines;
	if (_line >= 0 && _line < int(lines.size())) {
		current = lines[_line].text;
		sung = lines[_line].sungAt(_position);
		if (_line + 1 < int(lines.size())) {
			next = lines[_line + 1].text;
		}
	} else if (!lines.empty()) {
		current = QString::fromUtf8("\xE2\x99\xAA");
		next = lines.front().text;
	} else {
		current = Tr("No lyrics for this track", "Текст не найден");
	}
	const auto block = titleFont->height + 6 + lineFont->height + 4
		+ nextFont->height;
	auto top = (height() - block) / 2;
	p.setPen(st::windowSubTextFg);
	p.setFont(titleFont);
	p.drawText(
		left,
		top + titleFont->ascent,
		titleFont->elided(_title, available));
	top += titleFont->height + 6;
	p.setFont(lineFont);
	const auto shown = lineFont->elided(current, available);
	if (sung >= 0.) {
		// Sung words bright, the rest dim, filled up to the very letter.
		const auto whole = int(std::floor(sung));
		const auto part = sung - whole;
		const auto upto = std::clamp(whole, 0, int(shown.size()));
		auto fill = lineFont->width(shown.left(upto));
		if (upto < shown.size()) {
			fill += int(base::SafeRound(
				lineFont->width(shown.mid(upto, 1)) * part));
		}
		p.setPen(st::windowSubTextFg);
		p.drawText(left, top + lineFont->ascent, shown);
		p.save();
		p.setClipRect(left, top, fill, lineFont->height);
		p.setPen(st::windowBoldFg);
		p.drawText(left, top + lineFont->ascent, shown);
		p.restore();
	} else {
		p.setPen(st::windowBoldFg);
		p.drawText(left, top + lineFont->ascent, shown);
	}
	top += lineFont->height + 4;
	p.setPen(st::windowSubTextFg);
	p.setFont(nextFont);
	p.drawText(
		left,
		top + nextFont->ascent,
		nextFont->elided(next, available));

	if (_over) {
		const auto close = closeRect();
		p.setPen(Qt::NoPen);
		p.setBrush(st::windowBgOver);
		p.drawEllipse(close);
		const auto inset = close.width() / 3.;
		p.setPen(QPen(st::windowBoldFg->c, 1.6, Qt::SolidLine, Qt::RoundCap));
		const auto r = QRectF(close).marginsRemoved(
			{ inset, inset, inset, inset });
		p.drawLine(r.topLeft(), r.bottomRight());
		p.drawLine(r.topRight(), r.bottomLeft());
	}
}

void Karaoke::enterEventHook(QEnterEvent *e) {
	_over = true;
	update();
}

void Karaoke::leaveEventHook(QEvent *e) {
	_over = false;
	update();
}

void Karaoke::mousePressEvent(QMouseEvent *e) {
	if (e->button() != Qt::LeftButton) {
		return;
	}
	if (closeRect().contains(e->pos())) {
		close();
		return;
	}
	_pressed = true;
	_moved = false;
	_pressOffset = e->globalPosition().toPoint() - pos();
}

void Karaoke::mouseMoveEvent(QMouseEvent *e) {
	if (!_pressed) {
		return;
	}
	const auto target = e->globalPosition().toPoint() - _pressOffset;
	if (!_moved && (target - pos()).manhattanLength() < 3) {
		return;
	}
	_moved = true;
	move(target);
}

void Karaoke::mouseReleaseEvent(QMouseEvent *e) {
	if (_pressed && _moved) {
		snapToCorner();
	}
	_pressed = false;
}

void Karaoke::mouseDoubleClickEvent(QMouseEvent *e) {
	if (_open) {
		_open();
	}
}

void Karaoke::snapToCorner() {
	const auto screen = this->screen();
	if (!screen) {
		return;
	}
	const auto area = screen->availableGeometry();
	const auto snap = st::hoursgramKaraokeSnap;
	const auto margin = st::hoursgramKaraokeMargin;
	auto target = pos();
	if (x() - area.x() < snap) {
		target.setX(area.x() + margin);
	} else if (area.x() + area.width() - (x() + width()) < snap) {
		target.setX(area.x() + area.width() - width() - margin);
	}
	if (y() - area.y() < snap) {
		target.setY(area.y() + margin);
	} else if (area.y() + area.height() - (y() + height()) < snap) {
		target.setY(area.y() + area.height() - height() - margin);
	}
	move(target);
}

QPointer<Karaoke> KaraokeInstance;

std::unique_ptr<MusicWindow> GlobalWindow;

} // namespace

void ShowMusic(
		not_null<Window::SessionController*> controller,
		Section section,
		uint64 playlistId) {
	if (GlobalWindow && GlobalWindow->controller() != controller) {
		GlobalWindow = nullptr;
	}
	if (!GlobalWindow) {
		GlobalWindow = std::make_unique<MusicWindow>(controller);
		const auto raw = GlobalWindow.get();
		GlobalWindow->closed() | rpl::on_next([=] {
			crl::on_main([=] {
				if (GlobalWindow.get() == raw) {
					GlobalWindow = nullptr;
				}
			});
		}, controller->lifetime());
		controller->lifetime().add([=] {
			if (GlobalWindow.get() == raw) {
				GlobalWindow = nullptr;
			}
		});
	}
	GlobalWindow->showSection(section, playlistId);
	GlobalWindow->activate();
}

void ShowPlayer(not_null<Window::SessionController*> controller) {
	ShowMusic(
		controller,
		Player()->current(kType).audio()
			? Section::NowPlaying
			: Section::Home);
}

void ShowPlayerWindow(
		not_null<Window::SessionController*> controller,
		const AudioMsgId &audioId) {
	if (audioId.audio() && !(Player()->current(kType) == audioId)) {
		Queue::Instance().forget();
		Player()->play(audioId);
	}
	ShowMusic(controller, Section::NowPlaying);
}

void ToggleKaraoke(not_null<Window::SessionController*> controller) {
	if (const auto open = KaraokeInstance.data()) {
		open->close();
		return;
	}
	const auto karaoke = new Karaoke();
	KaraokeInstance = karaoke;
	const auto weak = base::make_weak(controller);
	karaoke->setOpenCallback([=] {
		if (const auto strong = weak.get()) {
			ShowPlayer(strong);
		}
	});
	// The track and its cover belong to the session: the window goes with it.
	controller->lifetime().add([guard = QPointer<Karaoke>(karaoke)] {
		if (const auto strong = guard.data()) {
			delete strong;
		}
	});
	const auto screen = controller->widget()->screen();
	if (screen) {
		const auto area = screen->availableGeometry();
		const auto margin = st::hoursgramKaraokeMargin;
		karaoke->move(
			area.x() + area.width() - karaoke->width() - margin,
			area.y() + area.height() - karaoke->height() - margin);
	}
	karaoke->show();
}

} // namespace HoursGram::Music
