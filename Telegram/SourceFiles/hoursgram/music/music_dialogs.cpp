/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "hoursgram/music/music_dialogs.h"

#include "hoursgram/music/music_import.h"
#include "hoursgram/music/music_playlists.h"
#include "hoursgram/music/music_wave.h"
#include "lang/lang_instance.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "styles/style_boxes.h"
#include "styles/style_edit_peer_members.h"
#include "styles/style_layers.h"
#include "styles/style_settings.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/continuous_sliders.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"

namespace HoursGram::Music {
namespace {

[[nodiscard]] bool UsesRu() {
	const auto id = Lang::GetInstance().id();
	const auto base = Lang::GetInstance().baseId();
	return id.startsWith(u"ru"_q) || base.startsWith(u"ru"_q);
}

[[nodiscard]] QString Tr(const char *en, const char *ru) {
	return UsesRu() ? QString::fromUtf8(ru) : QString::fromUtf8(en);
}

Ui::InputField *AddLabeledField(
		not_null<Ui::VerticalLayout*> container,
		const QString &label,
		const QString &placeholder,
		const QString &initial) {
	container->add(
		object_ptr<Ui::FlatLabel>(container, rpl::single(label), st::boxDividerLabel),
		st::boxRowPadding);
	const auto field = container->add(
		object_ptr<Ui::InputField>(
			container,
			st::defaultInputField,
			rpl::single(placeholder),
			initial),
		st::boxRowPadding);
	Ui::AddSkip(container);
	return field;
}

} // namespace

void ShowImportPlaylistBox(
		std::shared_ptr<Ui::Show> show,
		not_null<Main::Session*> session,
		Fn<void(uint64 playlistId)> onCreated) {
	show->showBox(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(Tr(
			"Import playlist by link",
			"Импорт плейлиста по ссылке")));
		box->setWidth(st::boxWideWidth);

		const auto container = box->verticalLayout();
		container->add(
			object_ptr<Ui::FlatLabel>(
				container,
				rpl::single(Tr(
					"Paste a playlist or album link from SoundCloud, Spotify, YouTube / YT Music, Yandex Music, or VK Music. Title, cover and tracks will be pulled automatically.",
					"Вставьте ссылку на плейлист или альбом из SoundCloud, Spotify, YouTube / YT Music, Яндекс Музыки или VK Музыки. Название, обложка и все треки подтянутся автоматически.")),
				st::boxLabel),
			st::boxRowPadding);
		Ui::AddSkip(container);

		const auto urlField = container->add(
			object_ptr<Ui::InputField>(
				container,
				st::defaultInputField,
				rpl::single(u"https://soundcloud.com/... / open.spotify.com/... / youtube.com/..."_q)),
			st::boxRowPadding);
		Ui::AddSkip(container);

		const auto status = container->add(
			object_ptr<Ui::FlatLabel>(
				container,
				rpl::single(QString()),
				st::boxDividerLabel),
			st::boxRowPadding);

		const auto busy = std::make_shared<bool>(false);
		const auto weakBox = base::make_weak(box.get());
		const auto startImport = [=] {
			if (*busy) {
				return;
			}
			const auto url = urlField->getLastText().trimmed();
			if (url.isEmpty()) {
				urlField->showError();
				return;
			}
			*busy = true;
			status->setText(Tr("Fetching playlist tracks...", "Загружаем плейлист и треки..."));
			ImportPlaylistFromUrl(url, [=](ImportedPlaylist pl, QString error) {
				*busy = false;
				if (!error.isEmpty()) {
					if (const auto b = weakBox.get()) {
						status->setText(error);
					}
					return;
				}
				const auto account = AccountOf(session);
				const auto count = int(pl.tracks.size());
				const auto id = Playlists::Instance().createImported(
					account,
					pl.title,
					pl.artworkUrl,
					pl.sourceUrl,
					pl.platform,
					std::move(pl.tracks));
				show->showToast(Tr("Imported: ", "Импортировано: ")
					+ pl.title
					+ u" ("_q + QString::number(count) + u")"_q);
				if (const auto b = weakBox.get()) {
					b->closeBox();
				}
				if (id && onCreated) {
					onCreated(id);
				}
			});
		};

		urlField->submits() | rpl::on_next([=] { startImport(); }, box->lifetime());

		box->addButton(
			rpl::single(Tr("Import", "Импортировать")),
			startImport);
		box->addButton(
			rpl::single(Tr("Platform APIs", "API площадок")),
			[=] { ShowPlatformApisBox(show); });
		box->addLeftButton(tr::lng_cancel(), [=] { box->closeBox(); });
	}));
}

void ShowPlatformApisBox(std::shared_ptr<Ui::Show> show) {
	show->showBox(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(Tr(
			"Music platform APIs",
			"API музыкальных площадок")));
		box->setWidth(st::boxWideWidth);

		const auto cfg = CurrentPlatformApis();
		const auto c = box->verticalLayout();
		c->add(
			object_ptr<Ui::FlatLabel>(
				c,
				rpl::single(Tr(
					"Connect optional API keys/tokens to import full playlists, private libraries and likes. Stored locally on your device only.",
					"Подключите API-ключи и токены площадок для полного импорта плейлистов и личных библиотек. Ключи хранятся только локально.")),
				st::boxLabel),
			st::boxRowPadding);
		Ui::AddSkip(c);

		const auto spotifyId = AddLabeledField(
			c, u"Spotify Client ID"_q, u"Client ID"_q, cfg.spotifyClientId);
		const auto spotifySecret = AddLabeledField(
			c, u"Spotify Client Secret"_q, u"Client Secret"_q, cfg.spotifyClientSecret);
		const auto ytKey = AddLabeledField(
			c, u"YouTube Data API v3 Key"_q, u"AIza..."_q, cfg.youtubeApiKey);
		const auto yandexTok = AddLabeledField(
			c, Tr("Yandex Music OAuth Token", "Токен Яндекс Музыки (OAuth)"), u"y0_..."_q, cfg.yandexToken);
		const auto vkTok = AddLabeledField(
			c, Tr("VK Music Token", "Токен VK Музыки"), u"vk1.a..."_q, cfg.vkToken);
		const auto scId = AddLabeledField(
			c, Tr("SoundCloud Client ID (optional)", "SoundCloud Client ID (необязательно)"), u"32 chars"_q, cfg.soundcloudClientId);

		box->addButton(tr::lng_settings_save(), [=] {
			PlatformApisConfig next;
			next.spotifyClientId = spotifyId->getLastText().trimmed();
			next.spotifyClientSecret = spotifySecret->getLastText().trimmed();
			next.youtubeApiKey = ytKey->getLastText().trimmed();
			next.yandexToken = yandexTok->getLastText().trimmed();
			next.vkToken = vkTok->getLastText().trimmed();
			next.soundcloudClientId = scId->getLastText().trimmed();
			SavePlatformApis(next);
			show->showToast(Tr("Platform APIs saved", "Настройки API площадок сохранены"));
			box->closeBox();
		});
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
	}));
}

void ShowWaveMixerBox(
		std::shared_ptr<Ui::Show> show,
		not_null<Main::Session*> session) {
	show->showBox(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(Tr(
			"My Wave — Priority Mixer",
			"Моя Волна — Настройка приоритетов")));
		box->setWidth(st::boxWideWidth);

		const auto state = std::make_shared<WaveSettings>(
			PersonalWave::Instance().settings());
		const auto c = box->verticalLayout();

		const auto likesCount = int(PersonalWave::Instance().likes().size());
		const auto histCount = int(PersonalWave::Instance().history().size());
		c->add(
			object_ptr<Ui::FlatLabel>(
				c,
				rpl::single(Tr(
					"Control what enters your Personal Wave and how strongly each source is prioritized (0% = off, 100% = top priority).",
					"Управляйте тем, что попадает в «Мою Волну» и какой источник в приоритете (0% = выкл, 100% = максимум).")
					+ u"\n"_q
					+ Tr("Likes: ", "Лайки: ") + QString::number(likesCount)
					+ u" • "_q
					+ Tr("History: ", "История: ") + QString::number(histCount)),
				st::boxLabel),
			st::boxRowPadding);
		Ui::AddSkip(c);

		auto addSlider = [&](const QString &title, int *target) {
			const auto label = c->add(
				object_ptr<Ui::FlatLabel>(
					c,
					rpl::single(title + u": "_q + QString::number(*target) + u"%"_q),
					st::boxDividerLabel),
				st::boxRowPadding);
			const auto slider = c->add(
				object_ptr<Ui::MediaSlider>(c, st::localStorageLimitSlider),
				st::boxRowPadding);
			slider->resize(slider->width(), st::localStorageLimitSlider.seekSize.height());
			slider->setValue(*target / 100.0);
			slider->setChangeProgressCallback([=](float64 value) {
				const auto pct = std::clamp(int(std::round(value * 100.0)), 0, 100);
				*target = pct;
				label->setText(title + u": "_q + QString::number(pct) + u"%"_q);
			});
			Ui::AddSkip(c);
		};

		addSlider(Tr("Likes & Favorites", "Лайки и избранное"), &state->weightLikes);
		addSlider(Tr("My Playlists", "Мои плейлисты"), &state->weightPlaylists);
		addSlider(Tr("Listening History", "История прослушиваний"), &state->weightHistory);
		addSlider(Tr("Imported Playlists (SC/Spotify/YT/VK/Yandex)", "Импортированные площадки (SC/Spotify/YT/VK/ЯМ)"), &state->weightImported);
		addSlider(Tr("Discoveries & New Releases", "Новинки и рекомендации"), &state->weightDiscovery);

		const auto account = AccountOf(session);
		const auto playlists = Playlists::Instance().list(account);
		if (!playlists.empty()) {
			Ui::AddDivider(c);
			Ui::AddSkip(c);
			c->add(
				object_ptr<Ui::FlatLabel>(
					c,
					rpl::single(Tr(
						"Include playlists in My Wave:",
						"Участвуют в «Моей Волне»:")),
					st::boxDividerLabel),
				st::boxRowPadding);
			for (const auto &pl : playlists) {
				const auto plId = pl.id;
				const auto included = std::find(
					state->excludedPlaylistIds.begin(),
					state->excludedPlaylistIds.end(),
					plId) == state->excludedPlaylistIds.end();
				const auto cb = c->add(
					object_ptr<Ui::Checkbox>(
						c,
						pl.title + u" ("_q + QString::number(pl.tracks.size()) + u")"_q,
						included,
						st::defaultCheckbox),
					st::boxRowPadding);
				cb->checkedChanges() | rpl::on_next([=](bool checked) {
					auto &ex = state->excludedPlaylistIds;
					ex.erase(std::remove(ex.begin(), ex.end(), plId), ex.end());
					if (!checked) {
						ex.push_back(plId);
					}
				}, cb->lifetime());
			}
			Ui::AddSkip(c);
		}

		Ui::AddDivider(c);
		Ui::AddSkip(c);
		QStringList blockedList;
		for (const auto &a : state->blockedArtists) {
			blockedList.push_back(a);
		}
		const auto blockedField = AddLabeledField(
			c,
			Tr("Exclude artists from Wave (comma-separated)", "Исключить исполнителей из Волны (через запятую)"),
			u"Artist 1, Artist 2"_q,
			blockedList.join(u", "_q));

		box->addButton(tr::lng_settings_save(), [=] {
			state->blockedArtists.clear();
			for (const auto &part : blockedField->getLastText().split(u","_q)) {
				const auto trimmed = part.trimmed();
				if (!trimmed.isEmpty()) {
					state->blockedArtists.push_back(trimmed);
				}
			}
			PersonalWave::Instance().saveSettings(*state);
			show->showToast(Tr("My Wave settings saved", "Настройки «Моей Волны» сохранены"));
			box->closeBox();
		});
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
	}));
}

} // namespace HoursGram::Music
