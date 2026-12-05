/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "hoursgram/music/music_wave.h"

#include "base/random.h"
#include "core/application.h"
#include "data/data_document.h"
#include "data/data_session.h"
#include "history/history_item.h"
#include "main/main_session.h"

#include <QtCore/QDateTime>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>

#include <algorithm>
#include <random>

namespace HoursGram::Music {
namespace {

constexpr auto kMaxHistory = 400;
constexpr auto kMaxLikes = 1000;

[[nodiscard]] QString WaveFilePath() {
	return cWorkingDir() + u"tdata/hoursgram_wave.json"_q;
}

[[nodiscard]] QString TrackKey(const QString &artist, const QString &title) {
	return (artist.trimmed() + u"::"_q + title.trimmed()).toLower();
}

[[nodiscard]] QJsonObject SerializeEntry(const WaveEntry &e) {
	QJsonObject o;
	o.insert(u"title"_q, e.title);
	o.insert(u"artist"_q, e.artist);
	if (!e.artworkUrl.isEmpty()) o.insert(u"artworkUrl"_q, e.artworkUrl);
	if (e.documentId) o.insert(u"document"_q, QString::number(e.documentId));
	if (e.peerId.value) o.insert(u"peer"_q, QString::number(e.peerId.value));
	if (e.msgId.bare) o.insert(u"msg"_q, QString::number(e.msgId.bare));
	if (!e.externalSource.isEmpty()) o.insert(u"externalSource"_q, e.externalSource);
	if (!e.externalId.isEmpty()) o.insert(u"externalId"_q, e.externalId);
	if (e.playCount > 0) o.insert(u"playCount"_q, e.playCount);
	if (e.lastPlayed > 0) o.insert(u"lastPlayed"_q, e.lastPlayed);
	return o;
}

[[nodiscard]] WaveEntry ParseEntry(const QJsonObject &o) {
	WaveEntry e;
	e.title = o.value(u"title"_q).toString();
	e.artist = o.value(u"artist"_q).toString();
	e.artworkUrl = o.value(u"artworkUrl"_q).toString();
	e.documentId = o.value(u"document"_q).toString().toULongLong();
	e.peerId = PeerId(o.value(u"peer"_q).toString().toULongLong());
	e.msgId = MsgId(o.value(u"msg"_q).toString().toLongLong());
	e.externalSource = o.value(u"externalSource"_q).toString();
	e.externalId = o.value(u"externalId"_q).toString();
	e.playCount = o.value(u"playCount"_q).toInt();
	e.lastPlayed = o.value(u"lastPlayed"_q).toVariant().toLongLong();
	return e;
}

[[nodiscard]] WaveEntry EntryFromQueueTrack(const QueueTrack &track) {
	WaveEntry e;
	e.title = track.chart.title;
	e.artist = track.chart.artist;
	e.artworkUrl = track.chart.artworkUrl;
	if (const auto doc = track.audio.audio()) {
		e.documentId = doc->id;
		e.peerId = track.audio.contextId().peer;
		e.msgId = track.audio.contextId().msg;
		if (const auto song = doc->song()) {
			if (e.title.isEmpty()) e.title = song->title;
			if (e.artist.isEmpty()) e.artist = song->performer;
		}
		if (e.title.isEmpty()) {
			e.title = doc->filename();
		}
	}
	if (track.soundcloud) {
		e.externalSource = u"soundcloud"_q;
		e.externalId = track.soundcloud->id;
		if (e.title.isEmpty()) e.title = track.soundcloud->title;
		if (e.artist.isEmpty()) e.artist = track.soundcloud->artist;
		if (e.artworkUrl.isEmpty()) e.artworkUrl = track.soundcloud->artworkUrl;
	}
	return e;
}

[[nodiscard]] QueueTrack QueueTrackFromEntry(
		not_null<Main::Session*> session,
		const WaveEntry &e) {
	QueueTrack qt;
	qt.chart.title = e.title;
	qt.chart.artist = e.artist;
	qt.chart.artworkUrl = e.artworkUrl;
	if (e.documentId && e.peerId.value && e.msgId.bare) {
		const auto item = session->data().message(e.peerId, e.msgId);
		const auto media = item ? item->media() : nullptr;
		const auto doc = media ? media->document() : nullptr;
		if (doc && doc->id == e.documentId) {
			qt.audio = AudioMsgId(doc, FullMsgId(e.peerId, e.msgId));
		}
	}
	if (!qt.audio && e.externalSource == u"soundcloud"_q && !e.externalId.isEmpty()) {
		auto sc = std::make_shared<ScTrack>();
		sc->id = e.externalId;
		sc->title = e.title;
		sc->artist = e.artist;
		sc->artworkUrl = e.artworkUrl;
		qt.soundcloud = std::move(sc);
	}
	return qt;
}

} // namespace

PersonalWave::PersonalWave() {
	load();
}

PersonalWave &PersonalWave::Instance() {
	static auto instance = PersonalWave();
	return instance;
}

void PersonalWave::load() {
	if (_loaded) {
		return;
	}
	_loaded = true;
	auto file = QFile(WaveFilePath());
	if (!file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto root = QJsonDocument::fromJson(file.readAll()).object();
	const auto s = root.value(u"settings"_q).toObject();
	if (!s.isEmpty()) {
		_settings.weightLikes = std::clamp(s.value(u"weightLikes"_q).toInt(85), 0, 100);
		_settings.weightPlaylists = std::clamp(s.value(u"weightPlaylists"_q).toInt(75), 0, 100);
		_settings.weightHistory = std::clamp(s.value(u"weightHistory"_q).toInt(65), 0, 100);
		_settings.weightImported = std::clamp(s.value(u"weightImported"_q).toInt(80), 0, 100);
		_settings.weightDiscovery = std::clamp(s.value(u"weightDiscovery"_q).toInt(45), 0, 100);
		for (const auto &v : s.value(u"excludedPlaylists"_q).toArray()) {
			const auto id = v.toString().toULongLong();
			if (id) _settings.excludedPlaylistIds.push_back(id);
		}
		for (const auto &v : s.value(u"blockedArtists"_q).toArray()) {
			const auto a = v.toString().trimmed();
			if (!a.isEmpty()) _settings.blockedArtists.push_back(a);
		}
	}
	for (const auto &v : root.value(u"likes"_q).toArray()) {
		auto e = ParseEntry(v.toObject());
		if (!e.title.isEmpty()) _likes.push_back(std::move(e));
	}
	for (const auto &v : root.value(u"history"_q).toArray()) {
		auto e = ParseEntry(v.toObject());
		if (!e.title.isEmpty()) _history.push_back(std::move(e));
	}
}

void PersonalWave::save() {
	QJsonObject s;
	s.insert(u"weightLikes"_q, _settings.weightLikes);
	s.insert(u"weightPlaylists"_q, _settings.weightPlaylists);
	s.insert(u"weightHistory"_q, _settings.weightHistory);
	s.insert(u"weightImported"_q, _settings.weightImported);
	s.insert(u"weightDiscovery"_q, _settings.weightDiscovery);
	QJsonArray excl;
	for (const auto id : _settings.excludedPlaylistIds) {
		excl.append(QString::number(id));
	}
	s.insert(u"excludedPlaylists"_q, excl);
	QJsonArray blocked;
	for (const auto &a : _settings.blockedArtists) {
		blocked.append(a);
	}
	s.insert(u"blockedArtists"_q, blocked);

	QJsonArray likesArr;
	for (const auto &e : _likes) likesArr.append(SerializeEntry(e));
	QJsonArray histArr;
	for (const auto &e : _history) histArr.append(SerializeEntry(e));

	QJsonObject root;
	root.insert(u"settings"_q, s);
	root.insert(u"likes"_q, likesArr);
	root.insert(u"history"_q, histArr);

	auto file = QSaveFile(WaveFilePath());
	if (file.open(QIODevice::WriteOnly)) {
		file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
		file.commit();
	}
	_changes.fire({});
}

WaveSettings PersonalWave::settings() const {
	return _settings;
}

void PersonalWave::saveSettings(const WaveSettings &settings) {
	_settings = settings;
	save();
}

void PersonalWave::recordPlay(const QueueTrack &track) {
	auto e = EntryFromQueueTrack(track);
	if (e.title.trimmed().isEmpty()) {
		return;
	}
	const auto key = TrackKey(e.artist, e.title);
	const auto now = QDateTime::currentSecsSinceEpoch();
	for (auto it = _history.begin(); it != _history.end(); ++it) {
		if (TrackKey(it->artist, it->title) == key) {
			e.playCount = it->playCount + 1;
			e.lastPlayed = now;
			_history.erase(it);
			_history.insert(_history.begin(), std::move(e));
			save();
			return;
		}
	}
	e.playCount = 1;
	e.lastPlayed = now;
	_history.insert(_history.begin(), std::move(e));
	if (int(_history.size()) > kMaxHistory) {
		_history.resize(kMaxHistory);
	}
	save();
}

void PersonalWave::toggleLike(const QueueTrack &track) {
	auto e = EntryFromQueueTrack(track);
	if (e.title.trimmed().isEmpty()) {
		return;
	}
	const auto key = TrackKey(e.artist, e.title);
	for (auto it = _likes.begin(); it != _likes.end(); ++it) {
		if (TrackKey(it->artist, it->title) == key) {
			_likes.erase(it);
			save();
			return;
		}
	}
	e.lastPlayed = QDateTime::currentSecsSinceEpoch();
	_likes.insert(_likes.begin(), std::move(e));
	if (int(_likes.size()) > kMaxLikes) {
		_likes.resize(kMaxLikes);
	}
	save();
}

bool PersonalWave::isLiked(const QString &artist, const QString &title) const {
	const auto key = TrackKey(artist, title);
	for (const auto &e : _likes) {
		if (TrackKey(e.artist, e.title) == key) {
			return true;
		}
	}
	return false;
}

std::vector<WaveEntry> PersonalWave::likes() const {
	return _likes;
}

std::vector<WaveEntry> PersonalWave::history() const {
	return _history;
}

void PersonalWave::blockArtist(const QString &artist) {
	const auto trimmed = artist.trimmed();
	if (trimmed.isEmpty() || isArtistBlocked(trimmed)) {
		return;
	}
	_settings.blockedArtists.push_back(trimmed);
	save();
}

void PersonalWave::unblockArtist(const QString &artist) {
	const auto target = artist.trimmed().toLower();
	auto &list = _settings.blockedArtists;
	list.erase(
		std::remove_if(list.begin(), list.end(), [&](const QString &s) {
			return s.trimmed().toLower() == target;
		}),
		list.end());
	save();
}

bool PersonalWave::isArtistBlocked(const QString &artist) const {
	if (artist.trimmed().isEmpty()) {
		return false;
	}
	const auto lower = artist.trimmed().toLower();
	for (const auto &b : _settings.blockedArtists) {
		if (lower.contains(b.trimmed().toLower())) {
			return true;
		}
	}
	return false;
}

void PersonalWave::setPlaylistExcluded(uint64 playlistId, bool excluded) {
	auto &list = _settings.excludedPlaylistIds;
	list.erase(std::remove(list.begin(), list.end(), playlistId), list.end());
	if (excluded) {
		list.push_back(playlistId);
	}
	save();
}

bool PersonalWave::isPlaylistExcluded(uint64 playlistId) const {
	return std::find(
		_settings.excludedPlaylistIds.begin(),
		_settings.excludedPlaylistIds.end(),
		playlistId) != _settings.excludedPlaylistIds.end();
}

std::vector<QueueTrack> PersonalWave::buildQueue(
		not_null<Main::Session*> session,
		const std::vector<QueueTrack> &discoveryPool,
		int limit) const {
	struct Bucket {
		int weight = 0;
		std::vector<QueueTrack> items;
	};
	std::vector<Bucket> buckets;

	auto addBucket = [&](int weight, std::vector<QueueTrack> items) {
		if (weight <= 0 || items.empty()) {
			return;
		}
		std::mt19937 rng(uint32(QDateTime::currentMSecsSinceEpoch() ^ items.size()));
		std::shuffle(items.begin(), items.end(), rng);
		buckets.push_back({ weight, std::move(items) });
	};

	// 1. Likes
	if (_settings.weightLikes > 0 && !_likes.empty()) {
		std::vector<QueueTrack> items;
		for (const auto &e : _likes) {
			if (!isArtistBlocked(e.artist)) {
				items.push_back(QueueTrackFromEntry(session, e));
			}
		}
		addBucket(_settings.weightLikes, std::move(items));
	}

	// 2. Local playlists & Imported external playlists
	std::vector<QueueTrack> localPlItems;
	std::vector<QueueTrack> importedPlItems;
	const auto account = AccountOf(session);
	for (const auto &pl : Playlists::Instance().list(account)) {
		if (isPlaylistExcluded(pl.id)) {
			continue;
		}
		const auto isImported = !pl.sourcePlatform.isEmpty();
		for (const auto &tr : pl.tracks) {
			if (isArtistBlocked(tr.performer)) {
				continue;
			}
			WaveEntry we;
			we.title = tr.title;
			we.artist = tr.performer;
			we.artworkUrl = tr.artworkUrl.isEmpty() ? pl.artworkUrl : tr.artworkUrl;
			we.documentId = tr.documentId;
			we.peerId = tr.peerId;
			we.msgId = tr.msgId;
			we.externalSource = tr.externalSource;
			we.externalId = tr.externalId;
			auto qt = QueueTrackFromEntry(session, we);
			if (isImported) {
				importedPlItems.push_back(std::move(qt));
			} else {
				localPlItems.push_back(std::move(qt));
			}
		}
	}
	addBucket(_settings.weightPlaylists, std::move(localPlItems));
	addBucket(_settings.weightImported, std::move(importedPlItems));

	// 3. Listening History
	if (_settings.weightHistory > 0 && !_history.empty()) {
		std::vector<QueueTrack> items;
		for (const auto &e : _history) {
			if (!isArtistBlocked(e.artist)) {
				items.push_back(QueueTrackFromEntry(session, e));
			}
		}
		addBucket(_settings.weightHistory, std::move(items));
	}

	// 4. Discovery pool (SoundCloud Wave / Charts)
	if (_settings.weightDiscovery > 0 && !discoveryPool.empty()) {
		std::vector<QueueTrack> items;
		for (const auto &qt : discoveryPool) {
			if (!isArtistBlocked(qt.chart.artist)) {
				items.push_back(qt);
			}
		}
		addBucket(_settings.weightDiscovery, std::move(items));
	}

	std::vector<QueueTrack> result;
	base::flat_set<QString> seen;
	std::mt19937 rng(uint32(QDateTime::currentMSecsSinceEpoch() + 1337));

	while (int(result.size()) < limit && !buckets.empty()) {
		int totalWeight = 0;
		for (const auto &b : buckets) {
			if (!b.items.empty()) totalWeight += b.weight;
		}
		if (totalWeight <= 0) {
			break;
		}
		int pick = int(rng() % uint32(totalWeight));
		Bucket *chosen = nullptr;
		for (auto &b : buckets) {
			if (b.items.empty()) continue;
			if (pick < b.weight) {
				chosen = &b;
				break;
			}
			pick -= b.weight;
		}
		if (!chosen || chosen->items.empty()) {
			break;
		}
		auto track = std::move(chosen->items.back());
		chosen->items.pop_back();
		const auto key = TrackKey(track.chart.artist, track.chart.title);
		if (!key.isEmpty() && !seen.emplace(key).second) {
			continue;
		}
		result.push_back(std::move(track));
	}
	return result;
}

rpl::producer<> PersonalWave::changes() const {
	return _changes.events();
}

} // namespace HoursGram::Music
