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
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_user.h"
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

#include <map>

namespace HoursGram::LocalGifts {
namespace {

using HoursGram::Music::Tr;

struct SessionSlugCache {
	Main::Session *session = nullptr;
	std::map<QString, Data::StarGift> gifts;
};

SessionSlugCache &SlugCache() {
	static auto cache = SessionSlugCache();
	return cache;
}

[[nodiscard]] std::optional<Data::StarGift> FindCached(
		not_null<Main::Session*> session,
		const QString &slug) {
	auto &c = SlugCache();
	if (c.session != session.get()) {
		c.session = session.get();
		c.gifts.clear();
		return std::nullopt;
	}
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
	auto &c = SlugCache();
	if (c.session != session.get()) {
		c.session = session.get();
		c.gifts.clear();
	}
	c.gifts.insert_or_assign(slug.toLower(), gift);
	if (gift.unique && !gift.unique->slug.isEmpty()) {
		c.gifts.insert_or_assign(gift.unique->slug.toLower(), gift);
	}
}

[[nodiscard]] bool IsValidSlug(const QString &slug) {
	static const QRegularExpression re(uR"(^[A-Za-z0-9][A-Za-z0-9_-]{2,63}$)"_q);
	return slug.contains('-') && re.match(slug).hasMatch();
}

} // namespace

QString ExtractGiftSlug(const QString &input) {
	auto s = input.trimmed();
	if (s.isEmpty()) {
		return QString();
	}
	// Strip surrounding angle brackets or punctuation if pasted from chat.
	while (s.startsWith('<') || s.startsWith('"') || s.startsWith('\'')) {
		s = s.mid(1).trimmed();
	}
	while (s.endsWith('>') || s.endsWith('"') || s.endsWith('\'') || s.endsWith(',')) {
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
	saved.mine = true;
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
	if (!peer->isSelf()) {
		done({});
		return;
	}
	const auto session = &peer->session();
	const auto userId = session->userId().bare;
	const auto stored = AyuSettings::getInstance().localOwnedGifts(userId);
	if (stored.isEmpty()) {
		done({});
		return;
	}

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
	// Reverse order so the most recently added gift appears first.
	const auto count = int(stored.size());
	for (auto idx = 0; idx < count; ++idx) {
		const auto &value = stored[count - 1 - idx];
		if (value.startsWith(u"slug:"_q, Qt::CaseInsensitive)) {
			const auto slug = value.mid(5).trimmed();
			if (IsValidSlug(slug)) {
				slugItems.push_back({ idx, value, slug });
			}
			continue;
		}
		const auto parts = value.split(':');
		if (parts.size() == 2 && parts[0] == u"telegram"_q) {
			auto ok = false;
			const auto id = parts[1].toULongLong(&ok);
			if (ok) {
				legacyItems.push_back({ idx, value, id, 0 });
			}
		} else if (parts.size() == 3 && parts[0] == u"nft"_q) {
			auto idOk = false;
			auto numOk = false;
			const auto id = parts[1].toULongLong(&idOk);
			const auto number = parts[2].toInt(&numOk);
			if (idOk && numOk && number > 0) {
				legacyItems.push_back({ idx, value, id, number });
			}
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
	st->slots.resize(count);
	st->pending = int(slugItems.size()) + (legacyItems.empty() ? 0 : 1);
	st->done = std::move(done);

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

	const auto weakSession = base::make_weak(session);
	for (const auto &item : slugItems) {
		ResolveSlug(session, item.slug, [=](std::optional<Data::StarGift> gift, QString) {
			if (gift.has_value()) {
				if (const auto strong = weakSession.get()) {
					st->slots[item.orderIndex] = ResolvedLocalGift{
						.storageId = item.storageId,
						.gift = MakeOwnedCopy(*gift, strong->user()),
					};
				}
			}
			finishOne();
		});
	}

	if (!legacyItems.empty()) {
		st->legacyApi = std::make_unique<Api::PremiumGiftCodeOptions>(peer);
		st->legacyApi->requestStarGifts() | rpl::on_error_done(
			[=](QString) {
				finishOne();
			},
			[=] {
				if (const auto strong = weakSession.get()) {
					const auto owner = strong->user();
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
				"Paste t.me/nft/... or fragment.com/gift/... links. The gift will appear in your profile header and Gifts tab with you shown as the owner (locally).",
				"Вставьте ссылки t.me/nft/... или fragment.com/gift/... Подарок появится сверху в профиле и снизу в меню подарков, и владельцем будете указаны вы (локально)."),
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

} // namespace HoursGram::LocalGifts
