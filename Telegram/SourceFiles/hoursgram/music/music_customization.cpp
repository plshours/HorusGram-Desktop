/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "hoursgram/music/music_customization.h"

#include "core/application.h"
#include "core/file_utilities.h"
#include "data/data_document.h"
#include "hoursgram/music/music_common.h"
#include "hoursgram/music/music_lyrics_loader.h"
#include "lang/lang_instance.h"
#include "lang/lang_keys.h"
#include "styles/style_boxes.h"
#include "styles/style_edit_peer_members.h"
#include "styles/style_layers.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/continuous_sliders.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QSaveFile>
#include <QtGui/QColor>

#include <algorithm>
#include <cmath>

namespace HoursGram::Music {
namespace {

constexpr auto kMaxMediaBytes = qint64(80) * 1024 * 1024;
constexpr auto kMaxLyricsBytes = qint64(1024) * 1024;

[[nodiscard]] QString StoreRoot() {
	return cWorkingDir() + u"tdata/hoursgram_music_custom/"_q;
}

[[nodiscard]] QString CoversDir() {
	return StoreRoot() + u"covers/"_q;
}

[[nodiscard]] QString ConfigPath() {
	return StoreRoot() + u"config.json"_q;
}

[[nodiscard]] QString NormalizeMetaPart(const QString &value) {
	return value.trimmed().toLower().simplified();
}

[[nodiscard]] QString SafeMediaSuffix(const QString &path) {
	const auto suffix = QFileInfo(path).suffix().toLower();
	static const auto kAllowed = QStringList{
		u"png"_q, u"jpg"_q, u"jpeg"_q, u"webp"_q, u"bmp"_q,
		u"mp4"_q, u"webm"_q, u"mov"_q, u"mkv"_q, u"m4v"_q, u"gif"_q,
	};
	return kAllowed.contains(suffix) ? suffix : QString();
}

[[nodiscard]] bool IsInsideStoreRoot(const QString &path) {
	if (path.isEmpty()) {
		return false;
	}
	const auto info = QFileInfo(path);
	if (!info.exists() || !info.isFile() || info.isSymLink()) {
		return false;
	}
	const auto rootCanon = QDir(StoreRoot()).canonicalPath();
	const auto fileCanon = info.canonicalFilePath();
	if (rootCanon.isEmpty() || fileCanon.isEmpty()) {
		return false;
	}
	const auto prefix = rootCanon.endsWith(QLatin1Char('/'))
		? rootCanon
		: (rootCanon + QLatin1Char('/'));
#if defined(Q_OS_WIN)
	return fileCanon.startsWith(prefix, Qt::CaseInsensitive);
#else
	return fileCanon.startsWith(prefix, Qt::CaseSensitive);
#endif
}

void SafeRemoveStoreFile(const QString &path) {
	if (IsInsideStoreRoot(path)) {
		QFile::remove(path);
	}
}

[[nodiscard]] bool CopyLocalMediaFile(
		const QString &sourcePath,
		const QString &destPath) {
	if (sourcePath.isEmpty() || destPath.isEmpty()) {
		return false;
	}
	const auto info = QFileInfo(sourcePath);
	if (!info.exists()
		|| !info.isFile()
		|| info.isSymLink()
		|| info.size() <= 0
		|| info.size() > kMaxMediaBytes) {
		return false;
	}
	QDir().mkpath(QFileInfo(destPath).absolutePath());
	const auto destInfo = QFileInfo(destPath);
	if (destInfo.exists() && destInfo.isSymLink()) {
		return false;
	}
	if (info.canonicalFilePath() == destInfo.canonicalFilePath()
		&& !info.canonicalFilePath().isEmpty()) {
		return true;
	}
	SafeRemoveStoreFile(destPath);
	return QFile::copy(sourcePath, destPath);
}

[[nodiscard]] QString HashKey(const QString &key) {
	return QString::fromLatin1(
		QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha1)
			.toHex()
			.left(20));
}

[[nodiscard]] QString MediaFilterAll() {
	return Tr(
		"Images & Videos (*.png *.jpg *.jpeg *.webp *.mp4 *.webm *.mov *.mkv *.gif)",
		"Фото и видео (*.png *.jpg *.jpeg *.webp *.mp4 *.webm *.mov *.mkv *.gif)");
}

[[nodiscard]] QString ImageFilterOnly() {
	return Tr(
		"Images (*.png *.jpg *.jpeg *.webp *.bmp)",
		"Изображения (*.png *.jpg *.jpeg *.webp *.bmp)");
}

[[nodiscard]] QString VideoFilterOnly() {
	return Tr(
		"Videos & GIF (*.mp4 *.webm *.mov *.mkv *.m4v *.gif)",
		"Видео и GIF (*.mp4 *.webm *.mov *.mkv *.m4v *.gif)");
}

[[nodiscard]] QString TrackDisplayName(const QueueTrack &track) {
	auto artist = track.chart.artist.trimmed();
	auto title = track.chart.title.trimmed();
	if (const auto doc = track.audio.audio()) {
		if (title.isEmpty()) {
			title = TrackTitle(doc);
		}
		if (artist.isEmpty()) {
			artist = TrackPerformer(doc);
		}
	}
	if (!artist.isEmpty() && !title.isEmpty()) {
		return artist + u" — "_q + title;
	}
	return !title.isEmpty() ? title : artist;
}

} // namespace

bool IsVideoMediaPath(const QString &path) {
	const auto s = QFileInfo(path).suffix().toLower();
	return (s == u"mp4"_q)
		|| (s == u"webm"_q)
		|| (s == u"mov"_q)
		|| (s == u"mkv"_q)
		|| (s == u"m4v"_q)
		|| (s == u"gif"_q);
}

QString TrackMetaKey(const QString &artist, const QString &title) {
	const auto a = NormalizeMetaPart(artist);
	const auto t = NormalizeMetaPart(title);
	if (a.isEmpty() && t.isEmpty()) {
		return QString();
	}
	return u"meta:"_q + a + u"|"_q + t;
}

QString TrackPrimaryKey(const QueueTrack &track) {
	if (const auto doc = track.audio.audio()) {
		return u"doc:"_q + QString::number(doc->id);
	}
	if (track.soundcloud && !track.soundcloud->id.isEmpty()) {
		return u"sc:"_q + track.soundcloud->id;
	}
	return TrackMetaKey(track);
}

QString TrackMetaKey(const QueueTrack &track) {
	auto artist = track.chart.artist;
	auto title = track.chart.title;
	if (const auto doc = track.audio.audio()) {
		if (title.trimmed().isEmpty()) {
			title = TrackTitle(doc);
		}
		if (artist.trimmed().isEmpty()) {
			artist = TrackPerformer(doc);
		}
	}
	return TrackMetaKey(artist, title);
}

PlayerCustomization &PlayerCustomization::Instance() {
	static PlayerCustomization instance;
	return instance;
}

PlayerCustomization::PlayerCustomization() {
	load();
}

void PlayerCustomization::load() {
	auto file = QFile(ConfigPath());
	if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto doc = QJsonDocument::fromJson(file.readAll());
	if (!doc.isObject()) {
		return;
	}
	const auto root = doc.object();
	_settings.bgMode = PlayerBgMode(std::clamp(
		root.value(u"bgMode"_q).toInt(0),
		0,
		2));
	const auto bgColor = root.value(u"bgColor"_q).toString();
	if (QColor(bgColor).isValid()) {
		_settings.bgColor = bgColor;
	}
	const auto bgMedia = root.value(u"bgMediaPath"_q).toString();
	if (IsInsideStoreRoot(bgMedia)) {
		_settings.bgMediaPath = bgMedia;
	} else if (_settings.bgMode == PlayerBgMode::Media) {
		_settings.bgMode = PlayerBgMode::Adaptive;
	}
	_settings.bgDim = std::clamp(root.value(u"bgDim"_q).toInt(48), 0, 85);
	_settings.bgBlur = std::clamp(root.value(u"bgBlur"_q).toInt(8), 0, 32);
	_settings.lyricsFontSize = std::clamp(
		root.value(u"lyricsFontSize"_q).toInt(21),
		16,
		30);
	_settings.lyricsLineGap = std::clamp(
		root.value(u"lyricsLineGap"_q).toInt(18),
		10,
		36);
	_settings.lyricsCentered = root.value(u"lyricsCentered"_q).toBool(false);
	_settings.showCoverGlow = root.value(u"showCoverGlow"_q).toBool(true);

	_tracks.clear();
	const auto tracksObj = root.value(u"tracks"_q).toObject();
	for (auto it = tracksObj.begin(); it != tracksObj.end(); ++it) {
		if (!it.value().isObject()) {
			continue;
		}
		const auto obj = it.value().toObject();
		TrackCustomEntry entry;
		const auto cover = obj.value(u"coverPath"_q).toString();
		if (IsInsideStoreRoot(cover)) {
			entry.coverPath = cover;
			entry.coverIsVideo = IsVideoMediaPath(cover);
		}
		entry.customLyrics = obj.value(u"customLyrics"_q).toString();
		if (!entry.empty()) {
			_tracks[it.key()] = std::move(entry);
		}
	}
}

void PlayerCustomization::save() const {
	QDir().mkpath(StoreRoot());
	QJsonObject root;
	root[u"bgMode"_q] = int(_settings.bgMode);
	root[u"bgColor"_q] = _settings.bgColor;
	root[u"bgMediaPath"_q] = _settings.bgMediaPath;
	root[u"bgDim"_q] = _settings.bgDim;
	root[u"bgBlur"_q] = _settings.bgBlur;
	root[u"lyricsFontSize"_q] = _settings.lyricsFontSize;
	root[u"lyricsLineGap"_q] = _settings.lyricsLineGap;
	root[u"lyricsCentered"_q] = _settings.lyricsCentered;
	root[u"showCoverGlow"_q] = _settings.showCoverGlow;

	QJsonObject tracksObj;
	for (const auto &[key, entry] : _tracks) {
		if (entry.empty()) {
			continue;
		}
		QJsonObject obj;
		if (!entry.coverPath.isEmpty()) {
			obj[u"coverPath"_q] = entry.coverPath;
		}
		if (!entry.customLyrics.isEmpty()) {
			obj[u"customLyrics"_q] = entry.customLyrics;
		}
		tracksObj[key] = obj;
	}
	root[u"tracks"_q] = tracksObj;

	auto file = QSaveFile(ConfigPath());
	if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
		file.commit();
	}
}

void PlayerCustomization::notify() {
	_changes.fire({});
}

PlayerLookSettings PlayerCustomization::settings() const {
	return _settings;
}

void PlayerCustomization::setSettings(const PlayerLookSettings &next) {
	_settings = next;
	_settings.bgDim = std::clamp(_settings.bgDim, 0, 85);
	_settings.bgBlur = std::clamp(_settings.bgBlur, 0, 32);
	_settings.lyricsFontSize = std::clamp(_settings.lyricsFontSize, 16, 30);
	_settings.lyricsLineGap = std::clamp(_settings.lyricsLineGap, 10, 36);
	if (!QColor(_settings.bgColor).isValid()) {
		_settings.bgColor = u"#0F1014"_q;
	}
	if (_settings.bgMode == PlayerBgMode::Media
		&& !IsInsideStoreRoot(_settings.bgMediaPath)) {
		_settings.bgMode = PlayerBgMode::Adaptive;
	}
	save();
	notify();
}

bool PlayerCustomization::setBackgroundMedia(const QString &sourcePath) {
	const auto suffix = SafeMediaSuffix(sourcePath);
	if (suffix.isEmpty()) {
		return false;
	}
	const auto prevPath = _settings.bgMediaPath;
	const auto dest = StoreRoot() + u"player_bg."_q + suffix;
	if (!CopyLocalMediaFile(sourcePath, dest)) {
		return false;
	}
	if (!prevPath.isEmpty() && prevPath != dest) {
		SafeRemoveStoreFile(prevPath);
	}
	_settings.bgMediaPath = dest;
	_settings.bgMode = PlayerBgMode::Media;
	save();
	notify();
	return true;
}

void PlayerCustomization::clearBackgroundMedia() {
	if (!_settings.bgMediaPath.isEmpty()) {
		SafeRemoveStoreFile(_settings.bgMediaPath);
		_settings.bgMediaPath.clear();
	}
	if (_settings.bgMode == PlayerBgMode::Media) {
		_settings.bgMode = PlayerBgMode::Adaptive;
	}
	save();
	notify();
}

TrackCustomEntry PlayerCustomization::trackCustom(
		const QueueTrack &track) const {
	const auto primary = TrackPrimaryKey(track);
	if (!primary.isEmpty()) {
		if (const auto it = _tracks.find(primary); it != _tracks.end()) {
			return it->second;
		}
	}
	const auto meta = TrackMetaKey(track);
	if (!meta.isEmpty()) {
		if (const auto it = _tracks.find(meta); it != _tracks.end()) {
			return it->second;
		}
	}
	return {};
}

TrackCustomEntry PlayerCustomization::trackCustom(
		DocumentData *document,
		const QString &artist,
		const QString &title) const {
	if (document) {
		const auto key = u"doc:"_q + QString::number(document->id);
		if (const auto it = _tracks.find(key); it != _tracks.end()) {
			return it->second;
		}
		const auto docMeta = TrackMetaKey(
			artist.isEmpty() ? TrackPerformer(document) : artist,
			title.isEmpty() ? TrackTitle(document) : title);
		if (!docMeta.isEmpty()) {
			if (const auto it = _tracks.find(docMeta); it != _tracks.end()) {
				return it->second;
			}
		}
	}
	const auto meta = TrackMetaKey(artist, title);
	if (!meta.isEmpty()) {
		if (const auto it = _tracks.find(meta); it != _tracks.end()) {
			return it->second;
		}
	}
	return {};
}

bool PlayerCustomization::setTrackCover(
		const QueueTrack &track,
		const QString &sourcePath) {
	const auto suffix = SafeMediaSuffix(sourcePath);
	if (suffix.isEmpty()) {
		return false;
	}
	const auto primary = TrackPrimaryKey(track);
	const auto meta = TrackMetaKey(track);
	const auto storageKey = !primary.isEmpty() ? primary : meta;
	if (storageKey.isEmpty()) {
		return false;
	}

	const auto dest = CoversDir() + HashKey(storageKey) + u"."_q + suffix;
	if (!CopyLocalMediaFile(sourcePath, dest)) {
		return false;
	}

	const auto applyTo = [&](const QString &key) {
		if (key.isEmpty()) {
			return;
		}
		auto &entry = _tracks[key];
		if (!entry.coverPath.isEmpty() && entry.coverPath != dest) {
			SafeRemoveStoreFile(entry.coverPath);
		}
		entry.coverPath = dest;
		entry.coverIsVideo = IsVideoMediaPath(dest);
	};
	applyTo(primary);
	if (!meta.isEmpty() && meta != primary) {
		applyTo(meta);
	}
	save();
	notify();
	return true;
}

void PlayerCustomization::clearTrackCover(const QueueTrack &track) {
	const auto primary = TrackPrimaryKey(track);
	const auto meta = TrackMetaKey(track);
	auto removedFile = QString();
	const auto clearKey = [&](const QString &key) {
		if (key.isEmpty()) {
			return;
		}
		if (const auto it = _tracks.find(key); it != _tracks.end()) {
			if (!it->second.coverPath.isEmpty()) {
				removedFile = it->second.coverPath;
				it->second.coverPath.clear();
				it->second.coverIsVideo = false;
			}
			if (it->second.empty()) {
				_tracks.erase(it);
			}
		}
	};
	clearKey(primary);
	if (!meta.isEmpty() && meta != primary) {
		clearKey(meta);
	}
	if (!removedFile.isEmpty()) {
		SafeRemoveStoreFile(removedFile);
	}
	save();
	notify();
}

bool PlayerCustomization::setTrackLyrics(
		const QueueTrack &track,
		const QString &lrcOrPlainText) {
	const auto trimmed = lrcOrPlainText.trimmed();
	if (trimmed.isEmpty()) {
		clearTrackLyrics(track);
		return true;
	}
	if (const auto doc = track.audio.audio()) {
		AttachLyrics(doc->id, trimmed.toUtf8());
	}
	const auto primary = TrackPrimaryKey(track);
	const auto meta = TrackMetaKey(track);
	if (!primary.isEmpty()) {
		_tracks[primary].customLyrics = trimmed;
	}
	if (!meta.isEmpty() && meta != primary) {
		_tracks[meta].customLyrics = trimmed;
	}
	save();
	notify();
	return true;
}

void PlayerCustomization::clearTrackLyrics(const QueueTrack &track) {
	if (const auto doc = track.audio.audio()) {
		DetachLyrics(doc->id);
	}
	const auto primary = TrackPrimaryKey(track);
	const auto meta = TrackMetaKey(track);
	const auto clearKey = [&](const QString &key) {
		if (key.isEmpty()) {
			return;
		}
		if (const auto it = _tracks.find(key); it != _tracks.end()) {
			it->second.customLyrics.clear();
			if (it->second.empty()) {
				_tracks.erase(it);
			}
		}
	};
	clearKey(primary);
	if (!meta.isEmpty() && meta != primary) {
		clearKey(meta);
	}
	save();
	notify();
}

rpl::producer<> PlayerCustomization::changes() const {
	return _changes.events();
}

void ShowPlayerSettingsBox(
		std::shared_ptr<Ui::Show> show,
		not_null<QWidget*> fileParent) {
	const auto safeParent = QPointer<QWidget>(fileParent.get());
	show->showBox(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(Tr(
			"Player Customization",
			"Настройка плеера")));
		box->setWidth(st::boxWideWidth);

		const auto state = std::make_shared<PlayerLookSettings>(
			PlayerCustomization::Instance().settings());
		const auto c = box->verticalLayout();

		c->add(
			object_ptr<Ui::FlatLabel>(
				c,
				rpl::single(Tr("Player background", "Фон плеера")),
				st::boxDividerLabel),
			st::boxRowPadding);

		const auto modeLabel = c->add(
			object_ptr<Ui::FlatLabel>(
				c,
				rpl::single(QString()),
				st::boxLabel),
			st::boxRowPadding);

		const auto refreshStatus = [=] {
			const auto cur = PlayerCustomization::Instance().settings();
			*state = cur;
			auto text = QString();
			if (cur.bgMode == PlayerBgMode::Adaptive) {
				text = Tr(
					"Current: Adaptive (matches track cover & glass)",
					"Сейчас: Адаптивный (под обложку трека и стекло)");
			} else if (cur.bgMode == PlayerBgMode::Solid) {
				text = Tr("Current: Solid color ", "Сейчас: Сплошной цвет ")
					+ cur.bgColor;
			} else {
				const auto isVid = IsVideoMediaPath(cur.bgMediaPath);
				text = (isVid
					? Tr("Current: Video background (", "Сейчас: Видео-фон (")
					: Tr("Current: Custom image (", "Сейчас: Своё фото ("))
					+ QFileInfo(cur.bgMediaPath).fileName()
					+ u")"_q;
			}
			modeLabel->setText(text);
		};
		refreshStatus();
		Ui::AddSkip(c);

		auto addActionRow = [&](
				const QString &label,
				Fn<void()> callback) {
			const auto btn = c->add(
				object_ptr<Ui::SettingsButton>(
					c,
					rpl::single(label),
					st::settingsButtonNoIcon));
			btn->setClickedCallback(std::move(callback));
		};

		addActionRow(
			Tr("Adaptive background (from cover)", "Адаптивный фон (от обложки)"),
			[=] {
				auto next = PlayerCustomization::Instance().settings();
				next.bgMode = PlayerBgMode::Adaptive;
				PlayerCustomization::Instance().setSettings(next);
				refreshStatus();
			});

		addActionRow(
			Tr("Choose custom photo or video background...", "Выбрать фото или видео для фона..."),
			[=] {
				FileDialog::GetOpenPath(
					safeParent ? safeParent.data() : box.get(),
					Tr("Choose player background", "Выберите фон плеера"),
					MediaFilterAll(),
					crl::guard(box, [=](FileDialog::OpenResult &&result) {
						if (result.paths.isEmpty()) {
							return;
						}
						if (PlayerCustomization::Instance().setBackgroundMedia(
								result.paths.front())) {
							refreshStatus();
							show->showToast(Tr(
								"Player background updated",
								"Фон плеера обновлён"));
						} else {
							show->showToast(Tr(
								"Unsupported file or too large (max 80 MB)",
								"Неподдерживаемый файл или слишком большой (макс. 80 МБ)"));
						}
					}));
			});

		addActionRow(
			Tr("Remove custom background", "Сбросить свой фон"),
			[=] {
				PlayerCustomization::Instance().clearBackgroundMedia();
				refreshStatus();
				show->showToast(Tr("Background reset", "Фон сброшен"));
			});

		Ui::AddSkip(c);
		c->add(
			object_ptr<Ui::FlatLabel>(
				c,
				rpl::single(Tr("Solid color presets (#RRGGBB)", "Сплошной цвет фона (#RRGGBB)")),
				st::boxDividerLabel),
			st::boxRowPadding);

		const auto colorField = c->add(
			object_ptr<Ui::InputField>(
				c,
				st::defaultInputField,
				rpl::single(u"#0F1014"_q),
				state->bgColor),
			st::boxRowPadding);

		const std::pair<const char*, const char*> presets[] = {
			{ "Графит (#0F1014)", "#0F1014" },
			{ "Полночь (#0D1322)", "#0D1322" },
			{ "Аметист (#181124)", "#181124" },
			{ "Бордо (#1E1014)", "#1E1014" },
			{ "Чёрный OLED (#050507)", "#050507" },
		};
		for (const auto &[name, hex] : presets) {
			const auto hexStr = QString::fromLatin1(hex);
			addActionRow(QString::fromUtf8(name), [=] {
				colorField->setText(hexStr);
				auto next = PlayerCustomization::Instance().settings();
				next.bgColor = hexStr;
				next.bgMode = PlayerBgMode::Solid;
				PlayerCustomization::Instance().setSettings(next);
				refreshStatus();
			});
		}
		colorField->submits() | rpl::on_next([=] {
			const auto hex = colorField->getLastText().trimmed();
			if (QColor(hex).isValid()) {
				auto next = PlayerCustomization::Instance().settings();
				next.bgColor = hex;
				next.bgMode = PlayerBgMode::Solid;
				PlayerCustomization::Instance().setSettings(next);
				refreshStatus();
			} else {
				colorField->showError();
			}
		}, box->lifetime());

		Ui::AddSkip(c);
		Ui::AddDivider(c);
		Ui::AddSkip(c);

		auto addSlider = [&](
				const QString &title,
				const QString &unit,
				int minVal,
				int maxVal,
				int initial,
				Fn<void(int)> onChange) {
			const auto label = c->add(
				object_ptr<Ui::FlatLabel>(
					c,
					rpl::single(title + u": "_q + QString::number(initial) + unit),
					st::boxDividerLabel),
				st::boxRowPadding);
			const auto slider = c->add(
				object_ptr<Ui::MediaSlider>(c, st::localStorageLimitSlider),
				st::boxRowPadding);
			slider->resize(
				slider->width(),
				st::localStorageLimitSlider.seekSize.height());
			const auto span = std::max(1, maxVal - minVal);
			const auto lastVal = std::make_shared<int>(initial);
			slider->setValue(float64(initial - minVal) / span);
			slider->setChangeProgressCallback([=](float64 value) {
				const auto v = std::clamp(
					minVal + int(std::lround(value * span)),
					minVal,
					maxVal);
				if (*lastVal == v) {
					return;
				}
				*lastVal = v;
				label->setText(title + u": "_q + QString::number(v) + unit);
				onChange(v);
			});
			Ui::AddSkip(c);
		};

		addSlider(
			Tr("Background dim", "Затемнение фона"),
			u"%"_q,
			0,
			85,
			state->bgDim,
			[=](int v) {
				auto next = PlayerCustomization::Instance().settings();
				next.bgDim = v;
				PlayerCustomization::Instance().setSettings(next);
			});

		addSlider(
			Tr("Background blur", "Размытие фона"),
			u" px"_q,
			0,
			32,
			state->bgBlur,
			[=](int v) {
				auto next = PlayerCustomization::Instance().settings();
				next.bgBlur = v;
				PlayerCustomization::Instance().setSettings(next);
			});

		addSlider(
			Tr("Lyrics font size", "Размер текста песен"),
			u" px"_q,
			16,
			30,
			state->lyricsFontSize,
			[=](int v) {
				auto next = PlayerCustomization::Instance().settings();
				next.lyricsFontSize = v;
				PlayerCustomization::Instance().setSettings(next);
			});

		addSlider(
			Tr("Lyrics line spacing", "Интервал между строками"),
			u" px"_q,
			10,
			36,
			state->lyricsLineGap,
			[=](int v) {
				auto next = PlayerCustomization::Instance().settings();
				next.lyricsLineGap = v;
				PlayerCustomization::Instance().setSettings(next);
			});

		const auto centerCb = c->add(
			object_ptr<Ui::Checkbox>(
				c,
				Tr("Center lyrics alignment", "Выравнивать текст песен по центру"),
				state->lyricsCentered,
				st::defaultCheckbox),
			st::boxRowPadding);
		centerCb->checkedChanges() | rpl::on_next([=](bool checked) {
			auto next = PlayerCustomization::Instance().settings();
			next.lyricsCentered = checked;
			PlayerCustomization::Instance().setSettings(next);
		}, centerCb->lifetime());
		Ui::AddSkip(c);

		const auto glowCb = c->add(
			object_ptr<Ui::Checkbox>(
				c,
				Tr("Soft glow around track cover", "Мягкая подсветка вокруг обложки"),
				state->showCoverGlow,
				st::defaultCheckbox),
			st::boxRowPadding);
		glowCb->checkedChanges() | rpl::on_next([=](bool checked) {
			auto next = PlayerCustomization::Instance().settings();
			next.showCoverGlow = checked;
			PlayerCustomization::Instance().setSettings(next);
		}, glowCb->lifetime());
		Ui::AddSkip(c);

		box->addButton(tr::lng_close(), [=] { box->closeBox(); });
	}));
}

void ShowTrackCustomizeBox(
		std::shared_ptr<Ui::Show> show,
		not_null<QWidget*> fileParent,
		QueueTrack track,
		QString currentLyricsText,
		Fn<void()> onUpdated) {
	const auto safeParent = QPointer<QWidget>(fileParent.get());
	show->showBox(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(Tr(
			"Customize Track",
			"Настройка трека")));
		box->setWidth(st::boxWideWidth);

		const auto c = box->verticalLayout();
		const auto name = TrackDisplayName(track);
		if (!name.isEmpty()) {
			c->add(
				object_ptr<Ui::FlatLabel>(
					c,
					rpl::single(name),
					st::boxTitle),
				st::boxRowPadding);
			Ui::AddSkip(c);
		}

		c->add(
			object_ptr<Ui::FlatLabel>(
				c,
				rpl::single(Tr("Cover art / Video cover", "Обложка / Видео вместо обложки")),
				st::boxDividerLabel),
			st::boxRowPadding);

		const auto coverStatus = c->add(
			object_ptr<Ui::FlatLabel>(
				c,
				rpl::single(QString()),
				st::boxLabel),
			st::boxRowPadding);

		const auto refreshCoverStatus = [=] {
			const auto custom = PlayerCustomization::Instance().trackCustom(track);
			if (custom.coverPath.isEmpty()) {
				coverStatus->setText(Tr(
					"Default track cover",
					"Используется стандартная обложка трека"));
			} else if (custom.coverIsVideo) {
				coverStatus->setText(
					Tr("Video cover: ", "Видео-обложка: ")
					+ QFileInfo(custom.coverPath).fileName());
			} else {
				coverStatus->setText(
					Tr("Custom image: ", "Своя обложка: ")
					+ QFileInfo(custom.coverPath).fileName());
			}
		};
		refreshCoverStatus();
		Ui::AddSkip(c);

		auto addActionRow = [&](
				const QString &label,
				Fn<void()> callback) {
			const auto btn = c->add(
				object_ptr<Ui::SettingsButton>(
					c,
					rpl::single(label),
					st::settingsButtonNoIcon));
			btn->setClickedCallback(std::move(callback));
		};

		addActionRow(
			Tr("Set custom photo cover...", "Поставить свою фото-обложку..."),
			[=] {
				FileDialog::GetOpenPath(
					safeParent ? safeParent.data() : box.get(),
					Tr("Choose cover image", "Выберите обложку трека"),
					ImageFilterOnly(),
					crl::guard(box, [=](FileDialog::OpenResult &&result) {
						if (result.paths.isEmpty()) {
							return;
						}
						if (PlayerCustomization::Instance().setTrackCover(
								track,
								result.paths.front())) {
							refreshCoverStatus();
							if (onUpdated) {
								onUpdated();
							}
							show->showToast(Tr(
								"Track cover updated",
								"Обложка трека обновлена"));
						} else {
							show->showToast(Tr(
								"Failed to load image",
								"Не удалось загрузить изображение"));
						}
					}));
			});

		addActionRow(
			Tr("Set video / GIF instead of cover...", "Поставить видео / GIF вместо обложки..."),
			[=] {
				FileDialog::GetOpenPath(
					safeParent ? safeParent.data() : box.get(),
					Tr("Choose video cover", "Выберите видео вместо обложки"),
					VideoFilterOnly(),
					crl::guard(box, [=](FileDialog::OpenResult &&result) {
						if (result.paths.isEmpty()) {
							return;
						}
						if (PlayerCustomization::Instance().setTrackCover(
								track,
								result.paths.front())) {
							refreshCoverStatus();
							if (onUpdated) {
								onUpdated();
							}
							show->showToast(Tr(
								"Video cover applied!",
								"Видео-обложка установлена!"));
						} else {
							show->showToast(Tr(
								"Unsupported video or too large (max 80 MB)",
								"Неподдерживаемое видео или файл больше 80 МБ"));
						}
					}));
			});

		addActionRow(
			Tr("Reset to default cover", "Вернуть стандартную обложку"),
			[=] {
				PlayerCustomization::Instance().clearTrackCover(track);
				refreshCoverStatus();
				if (onUpdated) {
					onUpdated();
				}
				show->showToast(Tr("Default cover restored", "Стандартная обложка возвращена"));
			});

		Ui::AddSkip(c);
		Ui::AddDivider(c);
		Ui::AddSkip(c);

		c->add(
			object_ptr<Ui::FlatLabel>(
				c,
				rpl::single(Tr(
					"Track lyrics (paste plain text or synced LRC [00:12.50])",
					"Текст трека (обычный текст или LRC с таймингами [00:12.50])")),
				st::boxDividerLabel),
			st::boxRowPadding);

		const auto existingCustom = PlayerCustomization::Instance().trackCustom(track);
		const auto initialLyrics = !existingCustom.customLyrics.isEmpty()
			? existingCustom.customLyrics
			: currentLyricsText;

		const auto lyricsField = c->add(
			object_ptr<Ui::InputField>(
				c,
				st::defaultInputField,
				Ui::InputField::Mode::MultiLine,
				rpl::single(Tr(
					"[00:05.00] First line...\n[00:09.50] Second line...",
					"[00:05.00] Первая строка...\n[00:09.50] Вторая строка...")),
				initialLyrics),
			st::boxRowPadding);
		lyricsField->setMaxLength(120000);
		Ui::AddSkip(c);

		addActionRow(
			Tr("Import lyrics from .lrc / .txt file...", "Загрузить текст из файла .lrc / .txt..."),
			[=] {
				FileDialog::GetOpenPath(
					safeParent ? safeParent.data() : box.get(),
					tr::hoursgram_LyricsAttach(tr::now),
					tr::hoursgram_LyricsFilter(tr::now),
					crl::guard(box, [=](FileDialog::OpenResult &&result) {
						auto bytes = result.remoteContent;
						if (bytes.isEmpty() && !result.paths.isEmpty()) {
							auto file = QFile(result.paths.front());
							if (file.size() <= kMaxLyricsBytes
								&& file.open(QIODevice::ReadOnly)) {
								bytes = file.read(kMaxLyricsBytes);
							}
						}
						if (!bytes.isEmpty()) {
							const auto parsed = ParseLyrics(bytes);
							const auto text = parsed.empty()
								? QString::fromUtf8(bytes)
								: SerializeLyrics(parsed);
							lyricsField->setText(text);
							show->showToast(Tr(
								"Lyrics loaded — click Save",
								"Текст загружен — нажмите «Сохранить»"));
						}
					}));
			});

		addActionRow(
			Tr("Clear custom lyrics (use auto-search)", "Сбросить свой текст (вернуть автопоиск)"),
			[=] {
				PlayerCustomization::Instance().clearTrackLyrics(track);
				lyricsField->setText(QString());
				if (onUpdated) {
					onUpdated();
				}
				show->showToast(Tr("Custom lyrics removed", "Свой текст сброшен"));
			});

		box->addButton(tr::lng_settings_save(), [=] {
			const auto text = lyricsField->getLastText();
			PlayerCustomization::Instance().setTrackLyrics(track, text);
			if (onUpdated) {
				onUpdated();
			}
			show->showToast(Tr("Track customization saved", "Настройки трека сохранены"));
			box->closeBox();
		});
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
	}));
}

} // namespace HoursGram::Music
