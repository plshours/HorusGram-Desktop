/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "hoursgram/music/music_import.h"

#include "core/application.h"
#include "hoursgram/music/music_soundcloud.h"

#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QUrl>
#include <QtCore/QUrlQuery>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

namespace HoursGram::Music {
namespace {

constexpr auto kMaxResponseBytes = qint64(16) * 1024 * 1024;
constexpr auto kTimeoutMs = 25000;
constexpr auto kUserAgent =
	"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
	"(KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36";

[[nodiscard]] QString ApisConfigPath() {
	return cWorkingDir() + u"tdata/hoursgram_music_apis.json"_q;
}

[[nodiscard]] QNetworkAccessManager &Net() {
	static auto *manager = new QNetworkAccessManager();
	return *manager;
}

[[nodiscard]] PlatformApisConfig &CachedApis() {
	static auto loaded = false;
	static auto cfg = PlatformApisConfig();
	if (!loaded) {
		loaded = true;
		auto file = QFile(ApisConfigPath());
		if (file.open(QIODevice::ReadOnly)) {
			const auto root = QJsonDocument::fromJson(file.readAll()).object();
			cfg.spotifyClientId = root.value(u"spotifyClientId"_q).toString().trimmed();
			cfg.spotifyClientSecret = root.value(u"spotifyClientSecret"_q).toString().trimmed();
			cfg.youtubeApiKey = root.value(u"youtubeApiKey"_q).toString().trimmed();
			cfg.yandexToken = root.value(u"yandexToken"_q).toString().trimmed();
			cfg.vkToken = root.value(u"vkToken"_q).toString().trimmed();
			cfg.soundcloudClientId = root.value(u"soundcloudClientId"_q).toString().trimmed();
		}
	}
	return cfg;
}

[[nodiscard]] QString UpgradeHttps(QString url) {
	if (url.startsWith(u"//"_q)) {
		return u"https:"_q + url;
	}
	if (url.startsWith(u"http://"_q)) {
		url.replace(0, 7, u"https://"_q);
	}
	return url;
}

[[nodiscard]] bool HostMatches(const QString &host, const QString &domain) {
	return host == domain || host.endsWith(u"."_q + domain);
}

[[nodiscard]] bool IsSafeHttpsUrl(const QUrl &url) {
	return url.isValid()
		&& url.scheme().compare(u"https"_q, Qt::CaseInsensitive) == 0
		&& !url.host().isEmpty()
		&& url.userInfo().isEmpty();
}

void HttpGet(
		const QUrl &url,
		Fn<void(QByteArray data, int status, QString error)> done,
		const std::vector<std::pair<QByteArray, QByteArray>> &headers = {}) {
	if (!IsSafeHttpsUrl(url)) {
		done({}, 0, u"Разрешены только защищённые ссылки https://"_q);
		return;
	}
	auto hasAuth = false;
	for (const auto &[k, _] : headers) {
		if (k.compare("Authorization", Qt::CaseInsensitive) == 0) {
			hasAuth = true;
			break;
		}
	}
	auto req = QNetworkRequest(url);
	req.setRawHeader("User-Agent", kUserAgent);
	req.setAttribute(
		QNetworkRequest::RedirectPolicyAttribute,
		hasAuth
			? QNetworkRequest::ManualRedirectPolicy
			: QNetworkRequest::NoLessSafeRedirectPolicy);
	req.setTransferTimeout(kTimeoutMs);
	for (const auto &[k, v] : headers) {
		req.setRawHeader(k, v);
	}
	auto *reply = Net().get(req);
	reply->setReadBufferSize(kMaxResponseBytes + 1);
	QObject::connect(reply, &QNetworkReply::finished, reply, [=] {
		const auto status = reply->attribute(
			QNetworkRequest::HttpStatusCodeAttribute).toInt();
		const auto bytes = reply->read(kMaxResponseBytes + 1);
		const auto err = (reply->error() == QNetworkReply::NoError)
			? QString()
			: reply->errorString();
		reply->deleteLater();
		if (bytes.size() > kMaxResponseBytes) {
			done({}, status, u"Ответ площадки слишком большой."_q);
			return;
		}
		done(bytes, status, err);
	});
}

// ---- SoundCloud playlist importer ----

void FetchScClientId(Fn<void(QString)> done) {
	const auto &cfg = CachedApis();
	if (!cfg.soundcloudClientId.isEmpty()) {
		done(cfg.soundcloudClientId);
		return;
	}
	auto file = QFile(SoundCloudCacheDir() + u"/client_id.txt"_q);
	if (file.open(QIODevice::ReadOnly)) {
		const auto cached = QString::fromUtf8(file.readAll()).trimmed();
		if (cached.size() == 32) {
			done(cached);
			return;
		}
	}
	HttpGet(QUrl(u"https://soundcloud.com/"_q), [=](QByteArray html, int, QString) {
		const auto text = QString::fromUtf8(html);
		auto re = QRegularExpression(uR"(https://a-v2\.sndcdn\.com/assets/[^"']+\.js)"_q);
		auto it = re.globalMatch(text);
		QStringList scripts;
		while (it.hasNext()) {
			scripts.push_back(it.next().captured());
		}
		if (scripts.isEmpty()) {
			done({});
			return;
		}
		std::reverse(scripts.begin(), scripts.end());
		const auto step = std::make_shared<Fn<void(int)>>();
		*step = [=](int idx) {
			if (idx >= scripts.size() || idx >= 8) {
				done({});
				return;
			}
			HttpGet(QUrl(scripts[idx]), [=](QByteArray js, int, QString) {
				const auto m = QRegularExpression(
					uR"(client_id["']?\s*[:=]\s*["']([A-Za-z0-9]{32})["'])"_q
				).match(QString::fromUtf8(js));
				if (m.hasMatch()) {
					const auto cid = m.captured(1);
					auto cache = QSaveFile(SoundCloudCacheDir() + u"/client_id.txt"_q);
					if (cache.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
						cache.write(cid.toUtf8());
						cache.commit();
					}
					done(cid);
				} else {
					(*step)(idx + 1);
				}
			});
		};
		(*step)(0);
	});
}

[[nodiscard]] PlaylistTrack ParseScTrackObj(const QJsonObject &obj) {
	PlaylistTrack t;
	t.title = obj.value(u"title"_q).toString().trimmed();
	const auto user = obj.value(u"user"_q).toObject();
	t.performer = obj.value(u"publisher_metadata"_q).toObject()
		.value(u"artist"_q).toString().trimmed();
	if (t.performer.isEmpty()) {
		t.performer = user.value(u"username"_q).toString().trimmed();
	}
	t.artworkUrl = UpgradeHttps(obj.value(u"artwork_url"_q).toString());
	if (t.artworkUrl.isEmpty()) {
		t.artworkUrl = UpgradeHttps(user.value(u"avatar_url"_q).toString());
	}
	t.artworkUrl.replace(u"-large."_q, u"-t500x500."_q);
	t.durationMs = obj.value(u"duration"_q).toInt();
	t.externalSource = u"soundcloud"_q;
	t.externalId = QString::number(obj.value(u"id"_q).toVariant().toLongLong());
	return t;
}

void ImportSoundCloud(
		const QString &sourceUrl,
		Fn<void(ImportedPlaylist, QString)> done) {
	FetchScClientId([=](QString clientId) {
		if (clientId.isEmpty()) {
			done({}, u"Не удалось получить client_id SoundCloud."_q);
			return;
		}
		QUrl api(u"https://api-v2.soundcloud.com/resolve"_q);
		QUrlQuery q;
		q.addQueryItem(u"url"_q, sourceUrl);
		q.addQueryItem(u"client_id"_q, clientId);
		api.setQuery(q);

		HttpGet(api, [=](QByteArray body, int status, QString err) {
			if (!err.isEmpty() || status >= 400) {
				done({}, u"Не удалось загрузить плейлист SoundCloud: "_q
					+ (err.isEmpty() ? QString::number(status) : err));
				return;
			}
			const auto root = QJsonDocument::fromJson(body).object();
			auto result = std::make_shared<ImportedPlaylist>();
			result->sourceUrl = sourceUrl;
			result->platform = u"soundcloud"_q;
			result->title = root.value(u"title"_q).toString().trimmed();
			result->artworkUrl = UpgradeHttps(root.value(u"artwork_url"_q).toString());
			result->artworkUrl.replace(u"-large."_q, u"-t500x500."_q);

			const auto tracksArr = root.value(u"tracks"_q).toArray();
			if (tracksArr.isEmpty() && root.value(u"kind"_q).toString() == u"track"_q) {
				auto single = ParseScTrackObj(root);
				if (single.valid()) {
					result->tracks.push_back(std::move(single));
				}
				done(*result, result->tracks.empty() ? u"Треки не найдены."_q : QString());
				return;
			}
			QStringList missingIds;
			for (const auto &v : tracksArr) {
				const auto obj = v.toObject();
				if (!obj.value(u"title"_q).toString().isEmpty()) {
					auto t = ParseScTrackObj(obj);
					if (t.valid()) {
						if (result->artworkUrl.isEmpty() && !t.artworkUrl.isEmpty()) {
							result->artworkUrl = t.artworkUrl;
						}
						result->tracks.push_back(std::move(t));
					}
				} else {
					const auto id = obj.value(u"id"_q).toVariant().toLongLong();
					if (id > 0) {
						missingIds.push_back(QString::number(id));
					}
				}
			}
			if (missingIds.isEmpty()) {
				done(*result, result->tracks.empty() ? u"В плейлисте SoundCloud нет треков."_q : QString());
				return;
			}
			// Fetch remaining stub track IDs in chunks of 50.
			const auto fetchChunk = std::make_shared<Fn<void(int)>>();
			*fetchChunk = [=](int offset) {
				if (offset >= missingIds.size()) {
					done(*result, result->tracks.empty() ? u"В плейлисте SoundCloud нет треков."_q : QString());
					return;
				}
				QStringList batch;
				for (int i = offset; i < missingIds.size() && i < offset + 50; ++i) {
					batch.push_back(missingIds[i]);
				}
				QUrl tracksUrl(u"https://api-v2.soundcloud.com/tracks"_q);
				QUrlQuery tq;
				tq.addQueryItem(u"ids"_q, batch.join(u","_q));
				tq.addQueryItem(u"client_id"_q, clientId);
				tracksUrl.setQuery(tq);
				HttpGet(tracksUrl, [=](QByteArray chunkBytes, int, QString) {
					const auto arr = QJsonDocument::fromJson(chunkBytes).array();
					for (const auto &item : arr) {
						auto t = ParseScTrackObj(item.toObject());
						if (t.valid()) {
							if (result->artworkUrl.isEmpty() && !t.artworkUrl.isEmpty()) {
								result->artworkUrl = t.artworkUrl;
							}
							result->tracks.push_back(std::move(t));
						}
					}
					(*fetchChunk)(offset + 50);
				});
			};
			(*fetchChunk)(0);
		});
	});
}

// ---- Spotify playlist / album importer ----

void ImportSpotifyEmbed(
		const QString &sourceUrl,
		const QString &kind,
		const QString &id,
		Fn<void(ImportedPlaylist, QString)> done) {
	const auto embedUrl = QUrl(
		u"https://open.spotify.com/embed/"_q + kind + u"/"_q + id);
	HttpGet(embedUrl, [=](QByteArray html, int status, QString err) {
		if (!err.isEmpty() || status >= 400) {
			done({}, u"Не удалось загрузить Spotify: "_q
				+ (err.isEmpty() ? QString::number(status) : err));
			return;
		}
		const auto text = QString::fromUtf8(html);
		const auto m = QRegularExpression(
			uR"(<script id="__NEXT_DATA__" type="application/json">(.*?)</script>)"_q,
			QRegularExpression::DotMatchesEverythingOption
		).match(text);
		if (!m.hasMatch()) {
			done({}, u"Spotify не вернул список треков. Подключите Spotify Client ID / Secret в «API площадок»."_q);
			return;
		}
		const auto root = QJsonDocument::fromJson(m.captured(1).toUtf8()).object();
		const auto entity = root.value(u"props"_q).toObject()
			.value(u"pageProps"_q).toObject()
			.value(u"state"_q).toObject()
			.value(u"data"_q).toObject()
			.value(u"entity"_q).toObject();
		ImportedPlaylist out;
		out.sourceUrl = sourceUrl;
		out.platform = u"spotify"_q;
		out.title = entity.value(u"name"_q).toString().trimmed();
		const auto coverSources = entity.value(u"coverArt"_q).toObject()
			.value(u"sources"_q).toArray();
		if (!coverSources.isEmpty()) {
			out.artworkUrl = UpgradeHttps(
				coverSources.first().toObject().value(u"url"_q).toString());
		}
		const auto trackList = entity.value(u"trackList"_q).toArray();
		for (const auto &v : trackList) {
			const auto obj = v.toObject();
			PlaylistTrack t;
			t.title = obj.value(u"title"_q).toString().trimmed();
			t.performer = obj.value(u"subtitle"_q).toString().trimmed();
			t.artworkUrl = out.artworkUrl;
			t.durationMs = obj.value(u"duration"_q).toInt();
			t.externalSource = u"spotify"_q;
			t.externalId = obj.value(u"uri"_q).toString();
			if (t.valid()) {
				out.tracks.push_back(std::move(t));
			}
		}
		done(std::move(out), out.tracks.empty()
			? u"В плейлисте Spotify не найдены треки."_q
			: QString());
	});
}

void ImportSpotify(
		const QString &sourceUrl,
		Fn<void(ImportedPlaylist, QString)> done) {
	const auto m = QRegularExpression(
		uR"(open\.spotify\.com/(?:intl-[a-z]+/)?(playlist|album)/([A-Za-z0-9]+))"_q
	).match(sourceUrl);
	if (!m.hasMatch()) {
		done({}, u"Укажите ссылку вида https://open.spotify.com/playlist/... или /album/..."_q);
		return;
	}
	const auto kind = m.captured(1);
	const auto id = m.captured(2);
	const auto cfg = CachedApis();
	if (cfg.spotifyClientId.isEmpty() || cfg.spotifyClientSecret.isEmpty()) {
		ImportSpotifyEmbed(sourceUrl, kind, id, std::move(done));
		return;
	}
	// Use official Spotify Client Credentials API when keys are provided.
	auto req = QNetworkRequest(QUrl(u"https://accounts.spotify.com/api/token"_q));
	req.setHeader(QNetworkRequest::ContentTypeHeader, u"application/x-www-form-urlencoded"_q);
	const auto creds = (cfg.spotifyClientId + u":"_q + cfg.spotifyClientSecret).toUtf8().toBase64();
	req.setRawHeader("Authorization", QByteArrayLiteral("Basic ") + creds);
	req.setTransferTimeout(kTimeoutMs);
	auto *reply = Net().post(req, QByteArrayLiteral("grant_type=client_credentials"));
	QObject::connect(reply, &QNetworkReply::finished, reply, [=] {
		const auto tokenJson = QJsonDocument::fromJson(reply->readAll()).object();
		const auto token = tokenJson.value(u"access_token"_q).toString();
		reply->deleteLater();
		if (token.isEmpty()) {
			ImportSpotifyEmbed(sourceUrl, kind, id, done);
			return;
		}
		const auto endpoint = (kind == u"album"_q)
			? (u"https://api.spotify.com/v1/albums/"_q + id)
			: (u"https://api.spotify.com/v1/playlists/"_q + id);
		HttpGet(
			QUrl(endpoint),
			[=](QByteArray body, int status, QString err) {
				if (!err.isEmpty() || status >= 400) {
					ImportSpotifyEmbed(sourceUrl, kind, id, done);
					return;
				}
				const auto root = QJsonDocument::fromJson(body).object();
				ImportedPlaylist out;
				out.sourceUrl = sourceUrl;
				out.platform = u"spotify"_q;
				out.title = root.value(u"name"_q).toString().trimmed();
				const auto images = root.value(u"images"_q).toArray();
				if (!images.isEmpty()) {
					out.artworkUrl = UpgradeHttps(images.first().toObject().value(u"url"_q).toString());
				}
				const auto items = root.value(u"tracks"_q).toObject().value(u"items"_q).toArray();
				for (const auto &v : items) {
					const auto entry = v.toObject();
					const auto trackObj = (kind == u"album"_q) ? entry : entry.value(u"track"_q).toObject();
					PlaylistTrack t;
					t.title = trackObj.value(u"name"_q).toString().trimmed();
					QStringList artists;
					for (const auto &a : trackObj.value(u"artists"_q).toArray()) {
						const auto n = a.toObject().value(u"name"_q).toString().trimmed();
						if (!n.isEmpty()) artists.push_back(n);
					}
					t.performer = artists.join(u", "_q);
					t.durationMs = trackObj.value(u"duration_ms"_q).toInt();
					t.externalSource = u"spotify"_q;
					t.externalId = trackObj.value(u"id"_q).toString();
					const auto albumImgs = trackObj.value(u"album"_q).toObject().value(u"images"_q).toArray();
					t.artworkUrl = !albumImgs.isEmpty()
						? UpgradeHttps(albumImgs.first().toObject().value(u"url"_q).toString())
						: out.artworkUrl;
					if (t.valid()) {
						out.tracks.push_back(std::move(t));
					}
				}
				done(std::move(out), out.tracks.empty() ? u"Треки Spotify не найдены."_q : QString());
			},
			{{ "Authorization", QByteArrayLiteral("Bearer ") + token.toUtf8() }});
	});
}

// ---- YouTube / YouTube Music playlist importer ----

void SplitYouTubeTitle(const QString &rawTitle, const QString &channel, QString &artist, QString &title) {
	auto cleaned = rawTitle.trimmed();
	cleaned.remove(QRegularExpression(uR"(\s*[\(\[](?:Official\s*(?:Music\s*)?Video|Official\s*Audio|Lyrics?|HD|4K|MV)[\)\]])"_q, QRegularExpression::CaseInsensitiveOption));
	const auto sep = cleaned.indexOf(u" - "_q);
	if (sep > 0) {
		artist = cleaned.left(sep).trimmed();
		title = cleaned.mid(sep + 3).trimmed();
		return;
	}
	title = cleaned;
	artist = channel;
	if (artist.endsWith(u" - Topic"_q)) {
		artist.chop(8);
	}
}

void ImportYouTube(
		const QString &sourceUrl,
		Fn<void(ImportedPlaylist, QString)> done) {
	const auto query = QUrlQuery(QUrl(sourceUrl));
	const auto listId = query.queryItemValue(u"list"_q).trimmed();
	if (listId.isEmpty()) {
		done({}, u"В ссылке YouTube отсутствует параметр list=..."_q);
		return;
	}
	const auto cfg = CachedApis();
	if (!cfg.youtubeApiKey.isEmpty()) {
		QUrl api(u"https://www.googleapis.com/youtube/v3/playlistItems"_q);
		QUrlQuery q;
		q.addQueryItem(u"part"_q, u"snippet"_q);
		q.addQueryItem(u"maxResults"_q, u"50"_q);
		q.addQueryItem(u"playlistId"_q, listId);
		q.addQueryItem(u"key"_q, cfg.youtubeApiKey);
		api.setQuery(q);
		HttpGet(api, [=](QByteArray body, int status, QString err) {
			if (!err.isEmpty() || status >= 400) {
				done({}, u"Ошибка YouTube API: "_q + (err.isEmpty() ? QString::number(status) : err));
				return;
			}
			const auto root = QJsonDocument::fromJson(body).object();
			ImportedPlaylist out;
			out.sourceUrl = sourceUrl;
			out.platform = u"youtube"_q;
			out.title = u"YouTube Playlist"_q;
			for (const auto &v : root.value(u"items"_q).toArray()) {
				const auto snip = v.toObject().value(u"snippet"_q).toObject();
				const auto rawTitle = snip.value(u"title"_q).toString();
				if (rawTitle == u"Deleted video"_q || rawTitle == u"Private video"_q) {
					continue;
				}
				const auto ch = snip.value(u"videoOwnerChannelTitle"_q).toString();
				PlaylistTrack t;
				SplitYouTubeTitle(rawTitle, ch, t.performer, t.title);
				const auto thumbs = snip.value(u"thumbnails"_q).toObject();
				auto art = thumbs.value(u"high"_q).toObject().value(u"url"_q).toString();
				if (art.isEmpty()) {
					art = thumbs.value(u"medium"_q).toObject().value(u"url"_q).toString();
				}
				t.artworkUrl = UpgradeHttps(art);
				if (out.artworkUrl.isEmpty() && !t.artworkUrl.isEmpty()) {
					out.artworkUrl = t.artworkUrl;
				}
				t.externalSource = u"youtube"_q;
				t.externalId = snip.value(u"resourceId"_q).toObject().value(u"videoId"_q).toString();
				if (t.valid()) {
					out.tracks.push_back(std::move(t));
				}
			}
			done(std::move(out), out.tracks.empty() ? u"Треки в плейлисте YouTube не найдены."_q : QString());
		});
		return;
	}
	// Public YouTube playlist HTML parser (no API key needed).
	HttpGet(
		QUrl(u"https://www.youtube.com/playlist?list="_q + listId),
		[=](QByteArray html, int status, QString err) {
			if (!err.isEmpty() || status >= 400) {
				done({}, u"Не удалось открыть плейлист YouTube: "_q
					+ (err.isEmpty() ? QString::number(status) : err));
				return;
			}
			const auto text = QString::fromUtf8(html);
			const auto marker = u"var ytInitialData = "_q;
			const auto start = text.indexOf(marker);
			if (start < 0) {
				done({}, u"Не удалось разобрать страницу YouTube. Добавьте YouTube API Key в «API площадок»."_q);
				return;
			}
			const auto jsonStart = start + marker.size();
			const auto jsonEnd = text.indexOf(u";</script>"_q, jsonStart);
			if (jsonEnd <= jsonStart) {
				done({}, u"Не удалось разобрать JSON плейлиста YouTube."_q);
				return;
			}
			const auto jsonText = text.mid(jsonStart, jsonEnd - jsonStart);
			const auto root = QJsonDocument::fromJson(jsonText.toUtf8()).object();

			ImportedPlaylist out;
			out.sourceUrl = sourceUrl;
			out.platform = u"youtube"_q;
			out.title = root.value(u"metadata"_q).toObject()
				.value(u"playlistMetadataRenderer"_q).toObject()
				.value(u"title"_q).toString().trimmed();
			if (out.title.isEmpty()) {
				out.title = u"YouTube Playlist"_q;
			}

			// Walk playlistVideoRenderer entries directly via regex fallback if deep nested.
			const auto tabs = root.value(u"contents"_q).toObject()
				.value(u"twoColumnBrowseResultsRenderer"_q).toObject()
				.value(u"tabs"_q).toArray();
			for (const auto &tab : tabs) {
				const auto sections = tab.toObject()
					.value(u"tabRenderer"_q).toObject()
					.value(u"content"_q).toObject()
					.value(u"sectionListRenderer"_q).toObject()
					.value(u"contents"_q).toArray();
				for (const auto &sec : sections) {
					const auto items = sec.toObject()
						.value(u"itemSectionRenderer"_q).toObject()
						.value(u"contents"_q).toArray();
					for (const auto &item : items) {
						const auto videos = item.toObject()
							.value(u"playlistVideoListRenderer"_q).toObject()
							.value(u"contents"_q).toArray();
						for (const auto &v : videos) {
							const auto r = v.toObject().value(u"playlistVideoRenderer"_q).toObject();
							if (r.isEmpty()) continue;
							const auto runs = r.value(u"title"_q).toObject().value(u"runs"_q).toArray();
							const auto rawTitle = runs.isEmpty()
								? QString()
								: runs.first().toObject().value(u"text"_q).toString();
							const auto byRuns = r.value(u"shortBylineText"_q).toObject().value(u"runs"_q).toArray();
							const auto ch = byRuns.isEmpty()
								? QString()
								: byRuns.first().toObject().value(u"text"_q).toString();
							PlaylistTrack t;
							SplitYouTubeTitle(rawTitle, ch, t.performer, t.title);
							const auto thumbs = r.value(u"thumbnail"_q).toObject().value(u"thumbnails"_q).toArray();
							if (!thumbs.isEmpty()) {
								t.artworkUrl = UpgradeHttps(
									thumbs.last().toObject().value(u"url"_q).toString());
							}
							if (out.artworkUrl.isEmpty() && !t.artworkUrl.isEmpty()) {
								out.artworkUrl = t.artworkUrl;
							}
							t.externalSource = u"youtube"_q;
							t.externalId = r.value(u"videoId"_q).toString();
							t.durationMs = r.value(u"lengthSeconds"_q).toString().toInt() * 1000;
							if (t.valid()) {
								out.tracks.push_back(std::move(t));
							}
						}
					}
				}
			}
			done(std::move(out), out.tracks.empty() ? u"Треки YouTube не найдены (возможно, плейлист приватный)."_q : QString());
		},
		{{ "Accept-Language", "en-US,en;q=0.9" }});
}

// ---- Yandex Music playlist / album importer ----

void ImportYandex(
		const QString &sourceUrl,
		Fn<void(ImportedPlaylist, QString)> done) {
	const auto cfg = CachedApis();
	std::vector<std::pair<QByteArray, QByteArray>> headers = {
		{ "Referer", "https://music.yandex.ru/" },
		{ "X-Retpath-Y", "https://music.yandex.ru/" },
	};
	if (!cfg.yandexToken.isEmpty()) {
		headers.push_back({ "Authorization", QByteArrayLiteral("OAuth ") + cfg.yandexToken.toUtf8() });
	}
	const auto mPl = QRegularExpression(
		uR"(music\.yandex\.[a-z]+/users/([^/\?]+)/playlists/([0-9]+))"_q
	).match(sourceUrl);
	const auto mAlb = QRegularExpression(
		uR"(music\.yandex\.[a-z]+/album/([0-9]+))"_q
	).match(sourceUrl);
	QUrl api;
	if (mPl.hasMatch()) {
		api = QUrl(u"https://music.yandex.ru/handlers/playlist.jsx"_q);
		QUrlQuery q;
		q.addQueryItem(u"owner"_q, mPl.captured(1));
		q.addQueryItem(u"kinds"_q, mPl.captured(2));
		api.setQuery(q);
	} else if (mAlb.hasMatch()) {
		api = QUrl(u"https://music.yandex.ru/handlers/album.jsx"_q);
		QUrlQuery q;
		q.addQueryItem(u"album"_q, mAlb.captured(1));
		api.setQuery(q);
	} else {
		done({}, u"Укажите ссылку Яндекс Музыки вида /users/.../playlists/... или /album/..."_q);
		return;
	}
	HttpGet(api, [=](QByteArray body, int status, QString err) {
		if (!err.isEmpty() || status >= 400) {
			done({}, u"Не удалось загрузить Яндекс Музыку (если плейлист приватный — добавьте OAuth-токен в «API площадок»)."_q);
			return;
		}
		const auto root = QJsonDocument::fromJson(body).object();
		const auto pl = root.contains(u"playlist"_q) ? root.value(u"playlist"_q).toObject() : root;
		ImportedPlaylist out;
		out.sourceUrl = sourceUrl;
		out.platform = u"yandex"_q;
		out.title = pl.value(u"title"_q).toString().trimmed();
		auto coverUri = pl.value(u"ogImage"_q).toString();
		if (coverUri.isEmpty()) {
			coverUri = pl.value(u"coverUri"_q).toString();
		}
		if (!coverUri.isEmpty()) {
			coverUri.replace(u"%%"_q, u"400x400"_q);
			out.artworkUrl = coverUri.startsWith(u"http"_q)
				? UpgradeHttps(coverUri)
				: (u"https://"_q + coverUri);
		}
		auto parseTracksArr = [&](const QJsonArray &arr) {
			for (const auto &v : arr) {
				const auto obj = v.toObject();
				PlaylistTrack t;
				t.title = obj.value(u"title"_q).toString().trimmed();
				QStringList artists;
				for (const auto &a : obj.value(u"artists"_q).toArray()) {
					const auto n = a.toObject().value(u"name"_q).toString().trimmed();
					if (!n.isEmpty()) artists.push_back(n);
				}
				t.performer = artists.join(u", "_q);
				auto tCover = obj.value(u"coverUri"_q).toString();
				if (!tCover.isEmpty()) {
					tCover.replace(u"%%"_q, u"400x400"_q);
					t.artworkUrl = tCover.startsWith(u"http"_q)
						? UpgradeHttps(tCover)
						: (u"https://"_q + tCover);
				} else {
					t.artworkUrl = out.artworkUrl;
				}
				t.durationMs = obj.value(u"durationMs"_q).toInt();
				t.externalSource = u"yandex"_q;
				t.externalId = obj.value(u"id"_q).toVariant().toString();
				if (t.valid()) {
					out.tracks.push_back(std::move(t));
				}
			}
		};
		if (pl.contains(u"tracks"_q)) {
			parseTracksArr(pl.value(u"tracks"_q).toArray());
		} else if (pl.contains(u"volumes"_q)) {
			for (const auto &vol : pl.value(u"volumes"_q).toArray()) {
				parseTracksArr(vol.toArray());
			}
		}
		done(std::move(out), out.tracks.empty() ? u"Треки в Яндекс Музыке не найдены."_q : QString());
	}, headers);
}

// ---- VK Music playlist importer ----

void ImportVk(
		const QString &sourceUrl,
		Fn<void(ImportedPlaylist, QString)> done) {
	const auto m = QRegularExpression(
		uR"((?:playlist|album)/(-?[0-9]+)_([0-9]+)(?:_([A-Za-z0-9]+))?|audio_playlist(-?[0-9]+)_([0-9]+)(?:%2F|/|_)([A-Za-z0-9]+)?)"_q
	).match(sourceUrl);
	if (!m.hasMatch()) {
		done({}, u"Укажите ссылку на плейлист VK вида https://vk.com/music/playlist/owner_id_album_id"_q);
		return;
	}
	const auto ownerId = !m.captured(1).isEmpty() ? m.captured(1) : m.captured(4);
	const auto albumId = !m.captured(2).isEmpty() ? m.captured(2) : m.captured(5);
	const auto accessKey = !m.captured(3).isEmpty() ? m.captured(3) : m.captured(6);
	const auto cfg = CachedApis();
	if (cfg.vkToken.isEmpty()) {
		done({}, u"Для импорта плейлистов VK Музыки подключите VK токен в «API площадок»."_q);
		return;
	}
	QUrl api(u"https://api.vk.com/method/audio.get"_q);
	QUrlQuery q;
	q.addQueryItem(u"owner_id"_q, ownerId);
	q.addQueryItem(u"album_id"_q, albumId);
	if (!accessKey.isEmpty()) {
		q.addQueryItem(u"access_key"_q, accessKey);
	}
	q.addQueryItem(u"count"_q, u"200"_q);
	q.addQueryItem(u"access_token"_q, cfg.vkToken);
	q.addQueryItem(u"v"_q, u"5.199"_q);
	api.setQuery(q);
	HttpGet(api, [=](QByteArray body, int status, QString err) {
		if (!err.isEmpty() || status >= 400) {
			done({}, u"Ошибка VK API: "_q + (err.isEmpty() ? QString::number(status) : err));
			return;
		}
		const auto root = QJsonDocument::fromJson(body).object();
		if (root.contains(u"error"_q)) {
			done({}, u"VK API: "_q + root.value(u"error"_q).toObject().value(u"error_msg"_q).toString());
			return;
		}
		const auto items = root.value(u"response"_q).toObject().value(u"items"_q).toArray();
		ImportedPlaylist out;
		out.sourceUrl = sourceUrl;
		out.platform = u"vk"_q;
		out.title = u"VK Playlist "_q + albumId;
		for (const auto &v : items) {
			const auto obj = v.toObject();
			PlaylistTrack t;
			t.title = obj.value(u"title"_q).toString().trimmed();
			t.performer = obj.value(u"artist"_q).toString().trimmed();
			t.durationMs = obj.value(u"duration"_q).toInt() * 1000;
			const auto thumb = obj.value(u"album"_q).toObject().value(u"thumb"_q).toObject();
			auto art = thumb.value(u"photo_600"_q).toString();
			if (art.isEmpty()) art = thumb.value(u"photo_300"_q).toString();
			t.artworkUrl = UpgradeHttps(art);
			if (out.artworkUrl.isEmpty() && !t.artworkUrl.isEmpty()) {
				out.artworkUrl = t.artworkUrl;
			}
			t.externalSource = u"vk"_q;
			t.externalId = QString::number(obj.value(u"id"_q).toVariant().toLongLong());
			if (t.valid()) {
				out.tracks.push_back(std::move(t));
			}
		}
		done(std::move(out), out.tracks.empty() ? u"Треки VK не найдены."_q : QString());
	});
}

} // namespace

PlatformApisConfig CurrentPlatformApis() {
	return CachedApis();
}

void SavePlatformApis(const PlatformApisConfig &config) {
	CachedApis() = config;
	QJsonObject root;
	root.insert(u"spotifyClientId"_q, config.spotifyClientId);
	root.insert(u"spotifyClientSecret"_q, config.spotifyClientSecret);
	root.insert(u"youtubeApiKey"_q, config.youtubeApiKey);
	root.insert(u"yandexToken"_q, config.yandexToken);
	root.insert(u"vkToken"_q, config.vkToken);
	root.insert(u"soundcloudClientId"_q, config.soundcloudClientId);
	const auto path = ApisConfigPath();
	auto file = QSaveFile(path);
	if (file.open(QIODevice::WriteOnly)) {
		file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
		if (file.commit()) {
			QFile::setPermissions(
				path,
				QFileDevice::ReadOwner | QFileDevice::WriteOwner);
		}
	}
}

void ImportPlaylistFromUrl(
		const QString &rawUrl,
		Fn<void(ImportedPlaylist playlist, QString error)> done) {
	const auto url = UpgradeHttps(rawUrl.trimmed());
	const auto parsed = QUrl(url);
	const auto host = parsed.host().toLower();
	if (!IsSafeHttpsUrl(parsed)) {
		done({}, u"Введите корректную ссылку https://..."_q);
		return;
	}
	if (HostMatches(host, u"soundcloud.com"_q)) {
		ImportSoundCloud(url, std::move(done));
	} else if (HostMatches(host, u"spotify.com"_q)) {
		ImportSpotify(url, std::move(done));
	} else if (HostMatches(host, u"youtube.com"_q) || host == u"youtu.be"_q) {
		ImportYouTube(url, std::move(done));
	} else if (host == u"music.yandex.ru"_q
		|| host == u"music.yandex.com"_q
		|| host == u"music.yandex.by"_q
		|| host == u"music.yandex.kz"_q) {
		ImportYandex(url, std::move(done));
	} else if (HostMatches(host, u"vk.com"_q) || HostMatches(host, u"vk.ru"_q)) {
		ImportVk(url, std::move(done));
	} else {
		done({}, u"Поддерживаются ссылки SoundCloud, Spotify, YouTube / YT Music, Яндекс Музыки и VK Музыки."_q);
	}
}

} // namespace HoursGram::Music
