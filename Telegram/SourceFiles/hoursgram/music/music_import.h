/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "hoursgram/music/music_playlists.h"

#include <QtCore/QString>
#include <vector>

namespace HoursGram::Music {

struct PlatformApisConfig {
	QString spotifyClientId;
	QString spotifyClientSecret;
	QString youtubeApiKey;
	QString yandexToken;
	QString vkToken;
	QString soundcloudClientId;
};

struct ImportedPlaylist {
	QString title;
	QString artworkUrl;
	QString sourceUrl;
	QString platform; // "soundcloud", "spotify", "youtube", "yandex", "vk"
	std::vector<PlaylistTrack> tracks;
};

[[nodiscard]] PlatformApisConfig CurrentPlatformApis();
void SavePlatformApis(const PlatformApisConfig &config);

// Detects the platform from a playlist/album URL (SoundCloud, Spotify,
// YouTube / YouTube Music, Yandex Music, VK Music) and fetches its title,
// cover artwork, and track list asynchronously.
void ImportPlaylistFromUrl(
	const QString &url,
	Fn<void(ImportedPlaylist playlist, QString error)> done);

} // namespace HoursGram::Music
