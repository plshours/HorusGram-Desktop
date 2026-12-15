// This is the source code of HorusGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
#include "hoursgram/market/local_gifts.h"

#include "api/api_premium.h"
#include "apiwrap.h"
#include "ayu/ayu_settings.h"
#include "base/weak_ptr.h"
#include "chat_helpers/compose/compose_show.h"
#include "data/data_changes.h"
#include "data/data_channel.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "history/history_item.h"
#include "hoursgram/customization/profile_style.h"
#include "hoursgram/music/music_common.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "settings/settings_credits_graphics.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_widgets.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "window/window_session_controller.h"

#include <QtCore/QRegularExpression>
#include <QtCore/QUrl>
#include <QtCore/QUrlQuery>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>

#include <map>
#include <set>

namespace HoursGram::LocalGifts {
namespace {

using HoursGram::Music::Tr;

constexpr auto kMaxSharedGiftsPerPost = 24;
constexpr auto kBioLimit = 70;
constexpr auto kBioLimitPremium = 140;

struct SessionSlugCache {
	Main::Session *session = nullptr;
	std::map<QString, Data::StarGift> gifts;
	std::map<std::pair<ChannelId, int64>, QStringList> postSlugs;
};

SessionSlugCache &SlugCache() {
	static auto cache = SessionSlugCache();
	return cache;
}

void EnsureSessionCache(not_null<Main::Session*> session) {
	auto &c = SlugCache();
	if (c.session != session.get()) {
		c.session = session.get();
		c.gifts.clear();
		c.postSlugs.clear();
	}
}

[[nodiscard]] std::optional<Data::StarGift> FindCached(
		not_null<Main::Session*> session,
		const QString &slug) {
	EnsureSessionCache(session);
	const auto &c = SlugCache();
	const auto it = c.gifts.find(slug.toLower());
	if (it != c.gifts.end()) {
		return it->second;
	}
	return std::nullopt;
}

void StoreCached(
		not_null<Main::Session*> session,
		const QString &slug,
		const Data::StarGift &gift) {
	EnsureSessionCache(session);
	auto &c = SlugCache();
	c.gifts.insert_or_assign(slug.toLower(), gift);
	if (gift.unique && !gift.unique->slug.isEmpty()) {
		c.gifts.insert_or_assign(gift.unique->slug.toLower(), gift);
	}
}

[[nodiscard]] bool IsValidSlug(const QString &slug) {
	static const QRegularExpression re(uR"(^[A-Za-z0-9][A-Za-z0-9_-]{2,63}$)"_q);
	return slug.contains('-') && re.match(slug).hasMatch();
}

[[nodiscard]] std::optional<int64> ParsePostId(const QString &text) {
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

[[nodiscard]] QStringList ExtractSlugsFromMessage(not_null<HistoryItem*> item) {
	QStringList out;
	const auto addCandidate = [&](const QString &raw) {
		if (out.size() >= kMaxSharedGiftsPerPost) {
			return;
		}
		const auto slug = ExtractGiftSlug(raw);
		if (!slug.isEmpty() && !out.contains(slug, Qt::CaseInsensitive)) {
			out.push_back(slug);
		}
	};
	const auto &orig = item->originalText();
	for (const auto &entity : orig.entities) {
		if (entity.type() == EntityType::CustomUrl && !entity.data().isEmpty()) {
			addCandidate(entity.data());
		} else if (entity.type() == EntityType::Url) {
			addCandidate(orig.text.mid(entity.offset(), entity.length()));
		}
	}
	const auto tokens = orig.text.split(
		QRegularExpression(uR"([\s,;]+)"_q),
		Qt::SkipEmptyParts);
	for (const auto &tok : tokens) {
		addCandidate(tok);
	}
	return out;
}

void LoadSharedSlugsForUser(
		not_null<UserData*> user,
		Fn<void(QStringList)> done) {
	const auto postId = HoursGram::Customization::GiftsPostOf(user);
	const auto channelId = user->personalChannelId();
	if (!postId || !channelId) {
		done({});
		return;
	}
	const auto session = &user->session();
	EnsureSessionCache(session);
	const auto key = std::make_pair(channelId, postId);
	if (const auto it = SlugCache().postSlugs.find(key);
			it != SlugCache().postSlugs.end()) {
		done(it->second);
		return;
	}
	const auto channel = session->data().channel(channelId);
	const auto msgId = MsgId(postId);
	if (const auto item = session->data().message(channel, msgId)) {
		const auto slugs = ExtractSlugsFromMessage(item);
		SlugCache().postSlugs.insert_or_assign(key, slugs);
		done(slugs);
		return;
	}
	const auto weakSession = base::make_weak(session);
	session->api().requestMessageData(channel, msgId, [=] {
		const auto strong = weakSession.get();
		if (!strong) {
			return;
		}
		const auto ch = strong->data().channel(channelId);
		if (const auto item = strong->data().message(ch, msgId)) {
			const auto slugs = ExtractSlugsFromMessage(item);
			EnsureSessionCache(strong);
			SlugCache().postSlugs.insert_or_assign(key, slugs);
			done(slugs);
		} else {
			done({});
		}
	});
}

} // namespace

QString ExtractGiftSlug(const QString &input) {
	auto s = input.trimmed();
	if (s.isEmpty()) {
		return QString();
	}
	while (s.startsWith('<') || s.startsWith('"') || s.startsWith('\'') || s.startsWith('(')) {
		s = s.mid(1).trimmed();
	}
	while (s.endsWith('>') || s.endsWith('"') || s.endsWith('\'') || s.endsWith(',') || s.endsWith(')')) {
		s.chop(1);
		s = s.trimmed();
	}

	if (s.startsWith(u"tg://"_q, Qt::CaseInsensitive)) {
		const auto url = QUrl(s);
		const auto q = QUrlQuery(url);
		const auto slug = q.queryItemValue(u"slug"_q).trimmed();
		return IsValidSlug(slug) ? slug : QString();
	}

	if (s.startsWith(u"t.me/"_q, Qt::CaseInsensitive)
		|| s.startsWith(u"telegram.me/"_q, Qt::CaseInsensitive)
		|| s.startsWith(u"fragment.com/"_q, Qt::CaseInsensitive)) {
		s = u"https://"_q + s;
	}

	if (s.startsWith(u"https://"_q, Qt::CaseInsensitive)
		|| s.startsWith(u"http://"_q, Qt::CaseInsensitive)) {
		const auto url = QUrl(s);
		if (!url.isValid()) {
			return QString();
		}
		const auto host = url.host().toLower();
		const auto path = url.path();
		const auto parts = path.split('/', Qt::SkipEmptyParts);
		if ((host == u"t.me"_q || host == u"telegram.me"_q)
			&& parts.size() >= 2
			&& parts[0].compare(u"nft"_q, Qt::CaseInsensitive) == 0) {
			const auto slug = parts[1].trimmed();
			return IsValidSlug(slug) ? slug : QString();
		}
		if (host == u"fragment.com"_q
			&& parts.size() >= 2
			&& parts[0].compare(u"gift"_q, Qt::CaseInsensitive) == 0) {
			const auto slug = parts[1].trimmed();
			return IsValidSlug(slug) ? slug : QString();
		}
		return QString();
	}

	return IsValidSlug(s) ? s : QString();
}

bool HasLocalSlug(
		not_null<Main::Session*> session,
		const QString &slug) {
	if (slug.isEmpty()) {
		return false;
	}
	const auto target = (u"slug:"_q + slug).toLower();
	const auto userId = session->userId().bare;
	for (const auto &entry : AyuSettings::getInstance().localOwnedGifts(userId)) {
		if (entry.toLower() == target) {
			return true;
		}
	}
	const auto self = session->user();
	const auto postId = HoursGram::Customization::GiftsPostOf(self);
	const auto channelId = self->personalChannelId();
	if (postId && channelId) {
		EnsureSessionCache(session);
		const auto it = SlugCache().postSlugs.find(std::make_pair(channelId, postId));
		if (it != SlugCache().postSlugs.end()
			&& it->second.contains(slug, Qt::CaseInsensitive)) {
			return true;
		}
	}
	return false;
}

Data::StarGift MakeOwnedCopy(
		const Data::StarGift &source,
		not_null<PeerData*> ownerPeer) {
	auto copy = source;
	if (copy.unique) {
		auto unique = std::make_shared<Data::UniqueGift>(*copy.unique);
		unique->ownerId = ownerPeer->id;
		unique->ownerName = ownerPeer->name();
		unique->ownerAddress = QString();
		unique->hostId = ownerPeer->id;
		unique->nanoTonForResale = -1;
		unique->starsForResale = -1;
		unique->onchainSale = false;
		unique->fixedSale = false;
		unique->mySale = false;
		copy.unique = std::move(unique);
	}
	return copy;
}

Data::SavedStarGift MakeSavedLocalGift(
		const Data::StarGift &gift,
		not_null<PeerData*> ownerPeer) {
	auto saved = Data::SavedStarGift{
		.info = MakeOwnedCopy(gift, ownerPeer),
	};
	saved.fromId = ownerPeer->id;
	saved.mine = ownerPeer->isSelf();
	saved.pinned = true;
	saved.hidden = false;
	return saved;
}

void ResolveSlug(
		not_null<Main::Session*> session,
		const QString &slug,
		Fn<void(std::optional<Data::StarGift>, QString error)> done) {
	const auto clean = slug.trimmed();
	if (!IsValidSlug(clean)) {
		done(std::nullopt, Tr(
			"Invalid gift link. Example: https://t.me/nft/PlushPepe-1",
			"Некорректная ссылка на подарок. Пример: https://t.me/nft/PlushPepe-1"));
		return;
	}
	if (const auto cached = FindCached(session, clean)) {
		done(cached, QString());
		return;
	}
	const auto weak = base::make_weak(session.get());
	session->api().request(
		MTPpayments_GetUniqueStarGift(MTP_string(clean))
	).done([=](const MTPpayments_UniqueStarGift &result) {
		const auto strong = weak.get();
		if (!strong) {
			return;
		}
		const auto &data = result.data();
		strong->data().processUsers(data.vusers());
		strong->data().processChats(data.vchats());
		if (const auto gift = Api::FromTL(strong, data.vgift())) {
			StoreCached(strong, clean, *gift);
			done(gift, QString());
		} else {
			done(std::nullopt, Tr(
				"Gift not found.",
				"Подарок не найден."));
		}
	}).fail([=](const MTP::Error &error) {
		done(std::nullopt, Tr(
			"Could not load gift: ",
			"Не удалось загрузить подарок: ") + error.type());
	}).send();
}

void LoadLocalGiftsForPeer(
		not_null<PeerData*> peer,
		Fn<void(std::vector<ResolvedLocalGift>)> done) {
	const auto user = peer->asUser();
	if (!user) {
		done({});
		return;
	}
	const auto session = &user->session();
	const auto peerId = user->id;
	const auto isSelf = user->isSelf();
	const auto weakSession = base::make_weak(session);

	LoadSharedSlugsForUser(user, [=](QStringList sharedSlugs) {
		const auto strong = weakSession.get();
		if (!strong) {
			return;
		}
		const auto ownerPeer = strong->data().peer(peerId);

		struct LegacySelection {
			int orderIndex = 0;
			QString storageId;
			uint64 giftId = 0;
			int number = 0;
		};
		struct SlugSelection {
			int orderIndex = 0;
			QString storageId;
			QString slug;
		};

		std::vector<SlugSelection> slugItems;
		std::vector<LegacySelection> legacyItems;
		std::set<QString> seenSlugs;
		auto orderCounter = 0;

		// 1. Own locally-stored gifts (newest first).
		if (isSelf) {
			const auto stored = AyuSettings::getInstance().localOwnedGifts(
				strong->userId().bare);
			for (auto i = int(stored.size()) - 1; i >= 0; --i) {
				const auto &value = stored[i];
				if (value.startsWith(u"slug:"_q, Qt::CaseInsensitive)) {
					const auto slug = value.mid(5).trimmed();
					const auto key = slug.toLower();
					if (IsValidSlug(slug) && seenSlugs.insert(key).second) {
						slugItems.push_back({ orderCounter++, value, slug });
					}
					continue;
				}
				const auto parts = value.split(':');
				if (parts.size() == 2 && parts[0] == u"telegram"_q) {
					auto ok = false;
					const auto id = parts[1].toULongLong(&ok);
					if (ok) {
						legacyItems.push_back({ orderCounter++, value, id, 0 });
					}
				} else if (parts.size() == 3 && parts[0] == u"nft"_q) {
					auto idOk = false;
					auto numOk = false;
					const auto id = parts[1].toULongLong(&idOk);
					const auto number = parts[2].toInt(&numOk);
					if (idOk && numOk && number > 0) {
						legacyItems.push_back({ orderCounter++, value, id, number });
					}
				}
			}
		}

		// 2. Bio-linked personal channel post gifts (visible to ALL HorusGram users!).
		for (const auto &slug : sharedSlugs) {
			const auto key = slug.toLower();
			if (IsValidSlug(slug) && seenSlugs.insert(key).second) {
				slugItems.push_back({ orderCounter++, QString(), slug });
			}
		}

		if (slugItems.empty() && legacyItems.empty()) {
			done({});
			return;
		}

		struct LoadState {
			std::vector<std::optional<ResolvedLocalGift>> slots;
			int pending = 0;
			bool delivered = false;
			Fn<void(std::vector<ResolvedLocalGift>)> done;
			std::unique_ptr<Api::PremiumGiftCodeOptions> legacyApi;
			rpl::lifetime legacyLifetime;
		};
		const auto st = std::make_shared<LoadState>();
		st->slots.resize(orderCounter);
		st->pending = int(slugItems.size()) + (legacyItems.empty() ? 0 : 1);
		st->done = done;

		const auto finishOne = [=] {
			if (--st->pending > 0 || st->delivered) {
				return;
			}
			st->delivered = true;
			std::vector<ResolvedLocalGift> out;
			out.reserve(st->slots.size());
			for (auto &slot : st->slots) {
				if (slot.has_value()) {
					out.push_back(std::move(*slot));
				}
			}
			st->done(std::move(out));
		};

		for (const auto &item : slugItems) {
			ResolveSlug(strong, item.slug, [=](std::optional<Data::StarGift> gift, QString) {
				if (gift.has_value()) {
					if (const auto s = weakSession.get()) {
						const auto owner = s->data().peer(peerId);
						st->slots[item.orderIndex] = ResolvedLocalGift{
							.storageId = item.storageId,
							.gift = MakeOwnedCopy(*gift, owner),
						};
					}
				}
				finishOne();
			});
		}

		if (!legacyItems.empty()) {
			st->legacyApi = std::make_unique<Api::PremiumGiftCodeOptions>(ownerPeer);
			st->legacyApi->requestStarGifts() | rpl::on_error_done(
				[=](QString) {
					finishOne();
				},
				[=] {
					if (const auto s = weakSession.get()) {
						const auto owner = s->data().peer(peerId);
						const auto &catalog = st->legacyApi->starGifts();
						for (const auto &sel : legacyItems) {
							for (const auto &gift : catalog) {
								if (gift.id != sel.giftId) {
									continue;
								}
								if (sel.number > 0) {
									auto model = Data::UniqueGiftModel{
										.document = gift.document,
									};
									model.name = u"HorusGram"_q;
									model.rarityValue = 1000;
									auto pattern = Data::UniqueGiftPattern{
										.document = gift.document,
									};
									pattern.name = u"HorusGram"_q;
									pattern.rarityValue = 1000;
									const auto unique = std::make_shared<Data::UniqueGift>(Data::UniqueGift{
										.id = CollectibleId(gift.id),
										.initialGiftId = gift.id,
										.slug = u"horusgram-"_q + QString::number(gift.id) + '-' + QString::number(sel.number),
										.title = u"HorusGram"_q,
										.ownerName = owner->name(),
										.ownerId = owner->id,
										.hostId = owner->id,
										.number = sel.number,
										.model = std::move(model),
										.pattern = std::move(pattern),
										.backdrop = gift.background
											? gift.background->backdrop()
											: Data::UniqueGiftBackdrop(),
									});
									auto nft = gift;
									nft.unique = unique;
									st->slots[sel.orderIndex] = ResolvedLocalGift{
										.storageId = sel.storageId,
										.gift = std::move(nft),
									};
								} else {
									st->slots[sel.orderIndex] = ResolvedLocalGift{
										.storageId = sel.storageId,
										.gift = gift,
									};
								}
								break;
							}
						}
					}
					finishOne();
				},
				st->legacyLifetime);
		}
	});
}

rpl::producer<int> PeerExtraGiftsCountValue(not_null<PeerData*> peer) {
	const auto user = peer->asUser();
	if (!user) {
		return rpl::single(0);
	}
	return rpl::producer<int>([=](auto consumer) {
		auto lifetime = rpl::lifetime();
		const auto session = &user->session();
		const auto peerId = user->id;
		const auto isSelf = user->isSelf();
		const auto weakSession = base::make_weak(session);
		const auto alive = std::make_shared<bool>(true);
		lifetime.add([alive] { *alive = false; });

		const auto recompute = [=] {
			const auto strong = weakSession.get();
			if (!strong || !*alive) {
				return;
			}
			const auto u = strong->data().user(peerToUser(peerId));
			LoadSharedSlugsForUser(u, [=](QStringList sharedSlugs) {
				const auto s = weakSession.get();
				if (!s || !*alive) {
					return;
				}
				std::set<QString> uniqueKeys;
				auto extraCount = 0;
				if (isSelf) {
					for (const auto &entry : AyuSettings::getInstance().localOwnedGifts(
							s->userId().bare)) {
						if (entry.startsWith(u"slug:"_q, Qt::CaseInsensitive)) {
							if (uniqueKeys.insert(entry.mid(5).trimmed().toLower()).second) {
								++extraCount;
							}
						} else if (!entry.isEmpty()) {
							++extraCount;
						}
					}
				}
				for (const auto &slug : sharedSlugs) {
					if (uniqueKeys.insert(slug.toLower()).second) {
						++extraCount;
					}
				}
				consumer.put_next_copy(extraCount);
			});
		};

		session->changes().peerFlagsValue(
			user,
			Data::PeerUpdate::Flag::About | Data::PeerUpdate::Flag::FullInfo
		) | rpl::on_next([=] {
			recompute();
		}, lifetime);

		if (isSelf) {
			AyuSettings::getInstance().localOwnedGiftsValue(
				session->userId().bare
			) | rpl::skip(1) | rpl::on_next([=] {
				recompute();
			}, lifetime);
		}
		return lifetime;
	}) | rpl::distinct_until_changed();
}

void ShowLocalGiftBox(
		std::shared_ptr<ChatHelpers::Show> show,
		not_null<PeerData*> ownerPeer,
		const Data::StarGift &gift) {
	if (!show) {
		return;
	}
	const auto owned = MakeOwnedCopy(gift, ownerPeer);
	show->show(Box(
		::Settings::GlobalStarGiftBox,
		show,
		owned,
		::Settings::StarGiftResaleInfo(),
		::Settings::CreditsEntryBoxStyleOverrides(),
		nullptr));
}

void ShowAddGiftByLinkBox(
		not_null<Window::SessionController*> controller,
		uint64 userId) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			"Add Local Gift by Link",
			"Добавить локальный подарок по ссылке")));

		const auto field = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			Ui::InputField::Mode::MultiLine,
			rpl::single(Tr(
				"https://t.me/nft/PlushPepe-1 (one or more links)",
				"https://t.me/nft/PlushPepe-1 (одна или несколько ссылок)")),
			QString()));
		box->setFocusCallback([=] { field->setFocusFast(); });

		const auto status = box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			Tr(
				"Paste t.me/nft/... or fragment.com/gift/... links. To let ALL HorusGram users see them on your profile, also link a post from your personal channel (just like Profile Banner).",
				"Вставьте ссылки t.me/nft/... или fragment.com/gift/... Чтобы их видели ВСЕ пользователи HorusGram в вашем профиле, также укажите пост из личного канала (как в Оформлении профиля → Баннер)."),
			st::boxDividerLabel));

		const auto weakBox = base::make_weak(box.get());
		const auto weakStatus = base::make_weak(status);
		const auto weakController = base::make_weak(controller.get());

		const auto submit = [=] {
			const auto raw = field->getLastText().trimmed();
			const auto tokens = raw.split(
				QRegularExpression(uR"([\s,;]+)"_q),
				Qt::SkipEmptyParts);
			QStringList slugs;
			for (const auto &tok : tokens) {
				const auto slug = ExtractGiftSlug(tok);
				if (!slug.isEmpty() && !slugs.contains(slug, Qt::CaseInsensitive)) {
					slugs.push_back(slug);
				}
			}
			if (slugs.isEmpty()) {
				field->showError();
				if (const auto s = weakStatus.get()) {
					s->setText(Tr(
						"No valid gift links found. Example: https://t.me/nft/PlushPepe-1",
						"Не найдено ссылок на подарки. Пример: https://t.me/nft/PlushPepe-1"));
				}
				return;
			}
			if (const auto s = weakStatus.get()) {
				s->setText(Tr("Loading gift info from Telegram...", "Загружаем данные подарка из Telegram..."));
			}

			struct Batch {
				int pending = 0;
				int added = 0;
				QString lastTitle;
				QString lastError;
			};
			const auto batch = std::make_shared<Batch>();
			batch->pending = int(slugs.size());

			const auto session = &controller->session();
			for (const auto &slug : slugs) {
				ResolveSlug(session, slug, [=](std::optional<Data::StarGift> gift, QString error) {
					if (gift.has_value()) {
						const auto canonical = (gift->unique && !gift->unique->slug.isEmpty())
							? gift->unique->slug
							: slug;
						const auto storageId = u"slug:"_q + canonical;
						if (AyuSettings::getInstance().addLocalGift(userId, storageId)) {
							++batch->added;
						}
						if (gift->unique) {
							batch->lastTitle = Data::UniqueGiftName(*gift->unique);
						} else {
							batch->lastTitle = canonical;
						}
					} else if (!error.isEmpty()) {
						batch->lastError = error;
					}

					if (--batch->pending > 0) {
						return;
					}
					if (batch->added > 0) {
						if (const auto ctrl = weakController.get()) {
							const auto msg = (batch->added == 1 && !batch->lastTitle.isEmpty())
								? (Tr("Added local gift: ", "Добавлен локальный подарок: ") + batch->lastTitle)
								: Tr("Added local gifts: %1", "Добавлено локальных подарков: %1").arg(batch->added);
							ctrl->showToast(msg);
						}
						if (const auto b = weakBox.get()) {
							b->closeBox();
						}
					} else if (const auto s = weakStatus.get()) {
						s->setText(!batch->lastError.isEmpty()
							? batch->lastError
							: Tr("Gift is already in your local list.", "Этот подарок уже есть в вашем локальном списке."));
					}
				});
			}
		};

		box->addButton(rpl::single(Tr("Add", "Добавить")), submit);
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
	}));
}

void ShowSharedGiftsPostBox(
		not_null<Window::SessionController*> controller,
		uint64 userId) {
	const auto session = &controller->session();
	const auto self = session->user();
	const auto currentPost = HoursGram::Customization::GiftsPostOf(self);

	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			"Show Gifts to All HorusGram Users",
			"Показ подарков всем в HorusGram")));

		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			Tr(
				"Works the same way as Profile Banner: publish a post with t.me/nft/... links in your personal channel and paste the link to that post here. Every HorusGram user opening your profile will see these gifts at the top, in the Gifts tab, and with you as the owner. Leave empty to disable.",
				"Работает точно так же, как баннер профиля: опубликуйте пост со ссылками t.me/nft/... в своём личном канале и вставьте сюда ссылку на этот пост. Каждый пользователь HorusGram, открыв ваш профиль, увидит эти подарки сверху, снизу во вкладке подарков и вас как владельца. Пусто — отключить."),
			st::boxDividerLabel));

		const auto postField = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			Ui::InputField::Mode::NoNewlines,
			rpl::single(Tr(
				"Link to post, like t.me/channel/12",
				"Ссылка на пост, например t.me/channel/12")),
			currentPost ? QString::number(currentPost) : QString()));
		box->setFocusCallback([=] { postField->setFocusFast(); });

		box->addLeftButton(
			rpl::single(Tr("Copy my links", "Скопировать ссылки")),
			[=] {
				QStringList links;
				for (const auto &entry : AyuSettings::getInstance().localOwnedGifts(userId)) {
					if (entry.startsWith(u"slug:"_q, Qt::CaseInsensitive)) {
						links.push_back(u"https://t.me/nft/"_q + entry.mid(5).trimmed());
					}
				}
				if (links.isEmpty()) {
					controller->showToast(Tr(
						"Add at least one gift by link first.",
						"Сначала добавьте хотя бы один подарок по ссылке."));
					return;
				}
				QGuiApplication::clipboard()->setText(links.join('\n'));
				controller->showToast(Tr(
					"Gift links copied — paste them into a post in your personal channel.",
					"Ссылки скопированы — вставьте их в пост своего личного канала."));
			});

		box->addButton(rpl::single(Tr("Save", "Сохранить")), [=] {
			const auto post = ParsePostId(postField->getLastText());
			if (!post) {
				postField->showError();
				return;
			}
			if (*post && !self->personalChannelId()) {
				controller->showToast(Tr(
					"Set a personal channel in your profile first.",
					"Сначала укажите личный канал в настройках профиля."));
				return;
			}
			const auto about = HoursGram::Customization::ReplaceGiftsPostInBio(
				self->about(),
				*post);
			const auto limit = self->isPremium() ? kBioLimitPremium : kBioLimit;
			if (about.size() > limit) {
				controller->showToast(Tr(
					"The bio is too long — shorten it by a few characters.",
					"«О себе» слишком длинное — сократите его на несколько символов."));
				return;
			}
			if (about != self->about()) {
				session->api().saveSelfBio(about);
			}
			// Drop cached slugs for this post so updates take effect immediately.
			if (const auto chId = self->personalChannelId()) {
				EnsureSessionCache(session);
				SlugCache().postSlugs.erase(std::make_pair(chId, *post));
			}
			controller->showToast(*post
				? Tr("Shared HorusGram gifts post saved.", "Пост с подарками привязан — теперь их видят все в HorusGram.")
				: Tr("Shared HorusGram gifts disabled.", "Показ подарков другим отключён."));
			box->closeBox();
		});
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
	}));
}

} // namespace HoursGram::LocalGifts
