/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "hoursgram/music/music_queue.h"

#include <QtCore/QString>

#include <map>
#include <memory>

class DocumentData;
class QWidget;

namespace Ui {
class Show;
} // namespace Ui

namespace HoursGram::Music {

enum class PlayerBgMode {
	Adaptive = 0,
	Solid = 1,
	Media = 2,
};

struct PlayerLookSettings {
	PlayerBgMode bgMode = PlayerBgMode::Adaptive;
	QString bgColor = u"#0F1014"_q;
	QString bgMediaPath;
	int bgDim = 48;          // 0..85 %
	int bgBlur = 8;          // 0..32 px
	int lyricsFontSize = 21; // 16..30 px
	int lyricsLineGap = 18;  // 10..36 px
	bool lyricsCentered = false;
	bool showCoverGlow = true;
};

struct TrackCustomEntry {
	QString coverPath;
	bool coverIsVideo = false;
	QString customLyrics;

	[[nodiscard]] bool empty() const {
		return coverPath.isEmpty() && customLyrics.isEmpty();
	}
};

[[nodiscard]] QString TrackPrimaryKey(const QueueTrack &track);
[[nodiscard]] QString TrackMetaKey(const QueueTrack &track);
[[nodiscard]] QString TrackMetaKey(
	const QString &artist,
	const QString &title);
[[nodiscard]] bool IsVideoMediaPath(const QString &path);

class PlayerCustomization final {
public:
	[[nodiscard]] static PlayerCustomization &Instance();

	[[nodiscard]] PlayerLookSettings settings() const;
	void setSettings(const PlayerLookSettings &next);

	bool setBackgroundMedia(const QString &sourcePath);
	void clearBackgroundMedia();

	[[nodiscard]] TrackCustomEntry trackCustom(const QueueTrack &track) const;
	[[nodiscard]] TrackCustomEntry trackCustom(
		DocumentData *document,
		const QString &artist,
		const QString &title) const;

	bool setTrackCover(
		const QueueTrack &track,
		const QString &sourcePath);
	void clearTrackCover(const QueueTrack &track);

	bool setTrackLyrics(
		const QueueTrack &track,
		const QString &lrcOrPlainText);
	void clearTrackLyrics(const QueueTrack &track);

	[[nodiscard]] rpl::producer<> changes() const;

private:
	PlayerCustomization();

	void load();
	void save() const;
	void notify();

	PlayerLookSettings _settings;
	std::map<QString, TrackCustomEntry> _tracks;
	rpl::event_stream<> _changes;

};

void ShowPlayerSettingsBox(
	std::shared_ptr<Ui::Show> show,
	not_null<QWidget*> fileParent);

void ShowTrackCustomizeBox(
	std::shared_ptr<Ui::Show> show,
	not_null<QWidget*> fileParent,
	QueueTrack track,
	QString currentLyricsText,
	Fn<void()> onUpdated = nullptr);

} // namespace HoursGram::Music
