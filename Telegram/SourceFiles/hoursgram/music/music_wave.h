/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "hoursgram/music/music_playlists.h"
#include "hoursgram/music/music_queue.h"

#include <QtCore/QString>
#include <vector>

namespace Main {
class Session;
} // namespace Main

namespace HoursGram::Music {

struct WaveEntry {
	QString title;
	QString artist;
	QString artworkUrl;
	DocumentId documentId = 0;
	PeerId peerId;
	MsgId msgId = 0;
	QString externalSource;
	QString externalId;
	int playCount = 0;
	qint64 lastPlayed = 0;
};

struct WaveSettings {
	// Source priority weights (0 = disabled, 100 = highest priority).
	int weightLikes = 85;
	int weightPlaylists = 75;
	int weightHistory = 65;
	int weightImported = 80;
	int weightDiscovery = 45;
	std::vector<uint64> excludedPlaylistIds;
	std::vector<QString> blockedArtists;
};

class PersonalWave final {
public:
	[[nodiscard]] static PersonalWave &Instance();

	[[nodiscard]] WaveSettings settings() const;
	void saveSettings(const WaveSettings &settings);

	void recordPlay(const QueueTrack &track);
	void toggleLike(const QueueTrack &track);
	[[nodiscard]] bool isLiked(const QString &artist, const QString &title) const;
	[[nodiscard]] std::vector<WaveEntry> likes() const;
	[[nodiscard]] std::vector<WaveEntry> history() const;

	void blockArtist(const QString &artist);
	void unblockArtist(const QString &artist);
	[[nodiscard]] bool isArtistBlocked(const QString &artist) const;

	void setPlaylistExcluded(uint64 playlistId, bool excluded);
	[[nodiscard]] bool isPlaylistExcluded(uint64 playlistId) const;

	// Builds a weighted, deduplicated personal Wave queue combining likes,
	// playlists, listening history, imported collections, and discoveries.
	[[nodiscard]] std::vector<QueueTrack> buildQueue(
		not_null<Main::Session*> session,
		const std::vector<QueueTrack> &discoveryPool,
		int limit = 60) const;

	[[nodiscard]] rpl::producer<> changes() const;

private:
	PersonalWave();
	void load();
	void save();

	WaveSettings _settings;
	std::vector<WaveEntry> _likes;
	std::vector<WaveEntry> _history;
	rpl::event_stream<> _changes;
	bool _loaded = false;
};

} // namespace HoursGram::Music
