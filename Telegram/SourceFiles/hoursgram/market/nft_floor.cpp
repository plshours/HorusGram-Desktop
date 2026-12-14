// This is the source code of HorusGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
#include "hoursgram/market/nft_floor.h"

#include "base/weak_ptr.h"
#include "core/click_handler_types.h"
#include "hoursgram/music/music_common.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/painter.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtCore/QDateTime>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QUrl>
#include <QtCore/QUrlQuery>
#include <QtGui/QMouseEvent>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <algorithm>
#include <cmath>
#include <map>

namespace HoursGram::Market {
namespace {

using HoursGram::Music::Tr;

constexpr auto kTimeoutMs = 12000;
constexpr auto kMaxResponseBytes = qint64(4) * 1024 * 1024;
constexpr auto kRateCacheTtlMs = qint64(5) * 60 * 1000;
constexpr auto kCollectionsCacheTtlMs = qint64(15) * 60 * 1000;
constexpr auto kResultCacheTtlMs = qint64(60) * 1000;
constexpr auto kUserAgent =
	"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
	"(KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36";

[[nodiscard]] QNetworkAccessManager &Net() {
	static auto *manager = new QNetworkAccessManager();
	return *manager;
}

// Strict HTTPS-only host allowlist: zero Telegram session data, cookies, or
// credentials are ever sent to any external marketplace endpoint.
[[nodiscard]] bool IsAllowedMarketUrl(const QUrl &url) {
	if (!url.isValid()
		|| url.scheme().compare(u"https"_q, Qt::CaseInsensitive) != 0
		|| !url.userInfo().isEmpty()
		|| url.port(-1) != -1) {
		return false;
	}
	const auto host = url.host().toLower();
	return host == u"proxy.thermos.gifts"_q
		|| host == u"portal-market.com"_q
		|| host == u"fragment.com"_q
		|| host == u"tonapi.io"_q;
}

void SafeGet(
		const QUrl &url,
		Fn<void(QByteArray data, int status, QString error)> done) {
	if (!IsAllowedMarketUrl(url)) {
		done({}, 0, u"Blocked host"_q);
		return;
	}
	auto req = QNetworkRequest(url);
	req.setRawHeader("User-Agent", kUserAgent);
	req.setRawHeader("Accept", "application/json,text/html,*/*");
	req.setAttribute(
		QNetworkRequest::RedirectPolicyAttribute,
		QNetworkRequest::UserVerifiedRedirectPolicy);
	req.setTransferTimeout(kTimeoutMs);
	auto *reply = Net().get(req);
	reply->setReadBufferSize(kMaxResponseBytes + 1);
	QObject::connect(reply, &QNetworkReply::redirected, reply,
		[=](const QUrl &target) {
			if (IsAllowedMarketUrl(target)) {
				Q_EMIT reply->redirectAllowed();
			} else {
				reply->abort();
			}
		});
	QObject::connect(reply, &QNetworkReply::finished, reply, [=] {
		const auto status = reply->attribute(
			QNetworkRequest::HttpStatusCodeAttribute).toInt();
		const auto bytes = reply->read(kMaxResponseBytes + 1);
		const auto err = (reply->error() == QNetworkReply::NoError)
			? QString()
			: reply->errorString();
		reply->deleteLater();
		if (bytes.size() > kMaxResponseBytes) {
			done({}, status, u"Response too large"_q);
			return;
		}
		done(bytes, status, err);
	});
}

void SafePostJson(
		const QUrl &url,
		const QJsonObject &body,
		Fn<void(QByteArray data, int status, QString error)> done) {
	if (!IsAllowedMarketUrl(url)) {
		done({}, 0, u"Blocked host"_q);
		return;
	}
	auto req = QNetworkRequest(url);
	req.setRawHeader("User-Agent", kUserAgent);
	req.setRawHeader("Accept", "application/json");
	req.setHeader(QNetworkRequest::ContentTypeHeader, u"application/json"_q);
	req.setAttribute(
		QNetworkRequest::RedirectPolicyAttribute,
		QNetworkRequest::ManualRedirectPolicy);
	req.setTransferTimeout(kTimeoutMs);
	const auto payload = QJsonDocument(body).toJson(QJsonDocument::Compact);
	auto *reply = Net().post(req, payload);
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
			done({}, status, u"Response too large"_q);
			return;
		}
		done(bytes, status, err);
	});
}

[[nodiscard]] QString NormalizeKey(const QString &s) {
	QString out;
	out.reserve(s.size());
	for (const auto ch : s.toLower()) {
		if (ch.isLetterOrNumber()) {
			out.append(ch);
		}
	}
	return out;
}

[[nodiscard]] double ParseNumberString(QString s) {
	s.remove(',');
	s.remove(' ');
	bool ok = false;
	const auto val = s.toDouble(&ok);
	return (ok && std::isfinite(val) && val > 0.) ? val : 0.;
}

[[nodiscard]] QString FormatTon(double ton) {
	if (ton <= 0.) {
		return u"—"_q;
	}
	if (ton >= 1000.) {
		return QString::number(ton, 'f', 0) + u" TON"_q;
	}
	if (ton >= 100.) {
		return QString::number(ton, 'f', 1) + u" TON"_q;
	}
	return QString::number(ton, 'f', 2) + u" TON"_q;
}

[[nodiscard]] QString FormatFiat(double ton, double tonUsd, double tonRub) {
	if (ton <= 0.) {
		return QString();
	}
	QStringList parts;
	if (tonUsd > 0.) {
		const auto usd = ton * tonUsd;
		parts.push_back(u"$"_q + QString::number(usd, 'f', usd >= 100. ? 0 : 2));
	}
	if (tonRub > 0.) {
		const auto rub = ton * tonRub;
		parts.push_back(QString::number(rub, 'f', 0) + u" ₽"_q);
	}
	return parts.join(u" • "_q);
}

struct TonRateCache {
	double usd = 0.;
	double rub = 0.;
	qint64 updatedAt = 0;
};

TonRateCache &RateCache() {
	static auto cache = TonRateCache();
	return cache;
}

void FetchTonRate(Fn<void(double usd, double rub)> done) {
	const auto now = QDateTime::currentMSecsSinceEpoch();
	const auto &cache = RateCache();
	if (cache.usd > 0. && (now - cache.updatedAt) < kRateCacheTtlMs) {
		done(cache.usd, cache.rub);
		return;
	}
	SafeGet(
		QUrl(u"https://tonapi.io/v2/rates?tokens=ton&currencies=usd,rub"_q),
		[=](QByteArray data, int, QString) {
			const auto prices = QJsonDocument::fromJson(data)
				.object()
				.value(u"rates"_q).toObject()
				.value(u"TON"_q).toObject()
				.value(u"prices"_q).toObject();
			const auto usd = prices.value(u"USD"_q).toDouble(0.);
			const auto rub = prices.value(u"RUB"_q).toDouble(0.);
			if (usd > 0.) {
				auto &c = RateCache();
				c.usd = usd;
				c.rub = rub;
				c.updatedAt = QDateTime::currentMSecsSinceEpoch();
			}
			done(usd > 0. ? usd : RateCache().usd, rub > 0. ? rub : RateCache().rub);
		});
}

struct CollectionEntry {
	QString name;
	QString slug;
	double globalFloorTon = 0.;
	int listedCount = 0;
};

struct CollectionsCache {
	std::vector<CollectionEntry> list;
	qint64 updatedAt = 0;
};

CollectionsCache &CachedCollections() {
	static auto cache = CollectionsCache();
	return cache;
}

void EnsureCollections(Fn<void(const std::vector<CollectionEntry>&)> done) {
	const auto now = QDateTime::currentMSecsSinceEpoch();
	auto &cache = CachedCollections();
	if (!cache.list.empty() && (now - cache.updatedAt) < kCollectionsCacheTtlMs) {
		done(cache.list);
		return;
	}
	SafeGet(
		QUrl(u"https://proxy.thermos.gifts/api/v1/collections"_q),
		[=](QByteArray data, int, QString) {
			auto &c = CachedCollections();
			const auto arr = QJsonDocument::fromJson(data).array();
			if (!arr.isEmpty()) {
				c.list.clear();
				c.list.reserve(arr.size());
				for (const auto &v : arr) {
					const auto obj = v.toObject();
					const auto name = obj.value(u"name"_q).toString().trimmed();
					if (name.isEmpty()) {
						continue;
					}
					const auto stats = obj.value(u"stats"_q).toObject();
					const auto floorNano = stats.value(u"floor"_q).toString().toDouble();
					CollectionEntry e;
					e.name = name;
					e.slug = NormalizeKey(name);
					e.globalFloorTon = floorNano > 0. ? (floorNano / 1e9) : 0.;
					e.listedCount = stats.value(u"count"_q).toInt(0);
					c.list.push_back(std::move(e));
				}
				c.updatedAt = QDateTime::currentMSecsSinceEpoch();
			}
			done(c.list);
		});
}

[[nodiscard]] CollectionEntry ResolveCollection(
		const QString &query,
		const std::vector<CollectionEntry> &list) {
	const auto norm = NormalizeKey(query);
	for (const auto &e : list) {
		if (e.slug == norm) {
			return e;
		}
	}
	for (const auto &e : list) {
		if (e.slug.startsWith(norm) || e.name.contains(query, Qt::CaseInsensitive)) {
			return e;
		}
	}
	for (const auto &e : list) {
		if (!norm.isEmpty() && e.slug.contains(norm)) {
			return e;
		}
	}
	CollectionEntry fallback;
	fallback.name = query.trimmed();
	fallback.slug = norm;
	return fallback;
}

struct CachedGiftEntry {
	GiftFloorResult result;
	qint64 at = 0;
};

std::map<QString, CachedGiftEntry> &GiftCache() {
	static auto map = std::map<QString, CachedGiftEntry>();
	return map;
}

[[nodiscard]] QString MarketplaceDeepLink(const QString &market, const QString &slug) {
	if (market == u"MRKT"_q) {
		return u"https://t.me/mrkt"_q;
	}
	if (market == u"Portals"_q) {
		return u"https://t.me/portals"_q;
	}
	if (market == u"Tonnel"_q) {
		return u"https://t.me/tonnel_network_bot"_q;
	}
	if (market == u"Fragment"_q) {
		return slug.isEmpty()
			? u"https://fragment.com/gifts"_q
			: (u"https://fragment.com/gifts/"_q + slug + u"?sort=price_asc&filter=sale"_q);
	}
	return u"https://getgems.io"_q;
}

[[nodiscard]] QString CleanUsername(QString raw) {
	raw = raw.trimmed();
	if (raw.startsWith(u"https://t.me/"_q, Qt::CaseInsensitive)) {
		raw = raw.mid(13);
	} else if (raw.startsWith(u"t.me/"_q, Qt::CaseInsensitive)) {
		raw = raw.mid(5);
	} else if (raw.startsWith(u"https://fragment.com/username/"_q, Qt::CaseInsensitive)) {
		raw = raw.mid(30);
	}
	if (raw.startsWith('@')) {
		raw = raw.mid(1);
	}
	const auto slash = raw.indexOf('/');
	if (slash >= 0) {
		raw = raw.left(slash);
	}
	const auto qmark = raw.indexOf('?');
	if (qmark >= 0) {
		raw = raw.left(qmark);
	}
	return raw.trimmed().toLower();
}

[[nodiscard]] QString LocalizeFragmentStatus(const QString &status) {
	const auto s = status.trimmed().toLower();
	if (s.contains(u"auction"_q)) {
		return Tr("On Auction", "На аукционе");
	}
	if (s.contains(u"sale"_q)) {
		return Tr("For Sale", "В продаже");
	}
	if (s.contains(u"sold"_q)) {
		return Tr("Sold", "Продан");
	}
	if (s.contains(u"available"_q)) {
		return Tr("Available", "Доступен к покупке");
	}
	if (s.contains(u"taken"_q)) {
		return Tr("Taken", "Занят");
	}
	return status.isEmpty() ? Tr("Not listed", "Не выставлен") : status;
}

class FloorCardWidget final : public Ui::RpWidget {
public:
	FloorCardWidget(
		QWidget *parent,
		const QString &title,
		const QString &subtitle,
		const QString &priceText,
		const QString &fiatText,
		bool highlight,
		const QString &openUrl)
	: RpWidget(parent)
	, _title(title)
	, _subtitle(subtitle)
	, _priceText(priceText)
	, _fiatText(fiatText)
	, _highlight(highlight)
	, _openUrl(openUrl) {
		setCursor(_openUrl.isEmpty() ? style::cur_default : style::cur_pointer);
		setMouseTracking(true);
		resize(width(), _highlight ? 74 : 58);
	}

protected:
	int resizeGetHeight(int newWidth) override {
		return _highlight ? 74 : 58;
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = Painter(this);
		auto hq = PainterHighQualityEnabler(p);

		const auto r = rect().adjusted(0, 2, 0, -2);
		const auto radius = _highlight ? 16. : 13.;

		if (_highlight) {
			auto fill = st::windowBgActive->c;
			fill.setAlphaF(_hovered ? 0.22 : 0.15);
			auto border = st::windowBgActive->c;
			border.setAlphaF(0.45);
			p.setBrush(fill);
			p.setPen(QPen(border, 1.2));
		} else {
			p.setBrush(_hovered ? st::windowBgOver : st::windowBg);
			auto border = st::windowFg->c;
			border.setAlphaF(0.08);
			p.setPen(QPen(border, 1.0));
		}
		p.drawRoundedRect(QRectF(r), radius, radius);

		const auto padX = 14;
		const auto rightWidth = std::max(
			st::semiboldFont->width(_priceText),
			st::normalFont->width(_fiatText)) + 8;
		const auto leftMax = std::max(r.width() - padX * 2 - rightWidth - 8, 40);

		const auto titleFont = _highlight ? st::boxTitleFont : st::semiboldFont;
		const auto titleTop = _subtitle.isEmpty()
			? (r.y() + (r.height() - titleFont->height) / 2)
			: (r.y() + (r.height() - titleFont->height - st::normalFont->height - 2) / 2);

		p.setFont(titleFont);
		p.setPen(_highlight ? st::windowActiveTextFg : st::windowBoldFg);
		p.drawTextLeft(
			r.x() + padX,
			titleTop,
			width(),
			titleFont->elided(_title, leftMax));

		if (!_subtitle.isEmpty()) {
			p.setFont(st::normalFont);
			p.setPen(st::windowSubTextFg);
			p.drawTextLeft(
				r.x() + padX,
				titleTop + titleFont->height + 2,
				width(),
				st::normalFont->elided(_subtitle, leftMax));
		}

		const auto priceTop = _fiatText.isEmpty()
			? (r.y() + (r.height() - st::semiboldFont->height) / 2)
			: (r.y() + (r.height() - st::semiboldFont->height - st::normalFont->height - 2) / 2);

		p.setFont(st::semiboldFont);
		p.setPen(_highlight ? st::windowBoldFg : st::windowFg);
		const auto priceW = st::semiboldFont->width(_priceText);
		p.drawTextLeft(
			r.x() + r.width() - padX - priceW,
			priceTop,
			width(),
			_priceText);

		if (!_fiatText.isEmpty()) {
			p.setFont(st::normalFont);
			p.setPen(st::windowSubTextFg);
			const auto fiatW = st::normalFont->width(_fiatText);
			p.drawTextLeft(
				r.x() + r.width() - padX - fiatW,
				priceTop + st::semiboldFont->height + 2,
				width(),
				_fiatText);
		}
	}

	void enterEventHook(QEnterEvent *e) override {
		_hovered = true;
		update();
	}

	void leaveEventHook(QEvent *e) override {
		_hovered = false;
		update();
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton && !_openUrl.isEmpty()) {
			UrlClickHandler::Open(_openUrl);
		}
	}

private:
	QString _title;
	QString _subtitle;
	QString _priceText;
	QString _fiatText;
	bool _highlight = false;
	bool _hovered = false;
	QString _openUrl;
};

} // namespace

void FetchGiftFloor(
		const QString &collectionQuery,
		const QString &modelQuery,
		Fn<void(GiftFloorResult)> done) {
	const auto trimmedQuery = collectionQuery.trimmed();
	const auto trimmedModel = modelQuery.trimmed();
	if (trimmedQuery.isEmpty()) {
		GiftFloorResult res;
		res.error = Tr("Enter an NFT gift name (e.g. Plush Pepe).", "Введите название NFT-подарка (например, Plush Pepe).");
		done(std::move(res));
		return;
	}

	const auto cacheKey = NormalizeKey(trimmedQuery) + u"|"_q + NormalizeKey(trimmedModel);
	const auto now = QDateTime::currentMSecsSinceEpoch();
	auto &cache = GiftCache();
	if (const auto it = cache.find(cacheKey); it != cache.end()) {
		if ((now - it->second.at) < kResultCacheTtlMs) {
			done(it->second.result);
			return;
		}
	}

	EnsureCollections([=](const std::vector<CollectionEntry> &collections) {
		const auto resolved = ResolveCollection(trimmedQuery, collections);

		struct State {
			GiftFloorResult result;
			int pending = 0;
			bool delivered = false;
			std::map<QString, MarketQuote> byMarket;
			Fn<void(GiftFloorResult)> done;
			QString cacheKey;
		};
		const auto st = std::make_shared<State>();
		st->result.collection = resolved.name;
		st->result.model = trimmedModel;
		st->result.slug = resolved.slug;
		st->done = done;
		st->cacheKey = cacheKey;

		// Pre-populate marketplace slots so user always sees MRKT, Portals, Tonnel, Fragment.
		for (const auto &m : { u"MRKT"_q, u"Portals"_q, u"Tonnel"_q, u"Fragment"_q, u"Getgems"_q }) {
			MarketQuote q;
			q.market = m;
			q.openUrl = MarketplaceDeepLink(m, resolved.slug);
			st->byMarket[m] = std::move(q);
		}

		const auto finishOne = [=] {
			if (--st->pending > 0 || st->delivered) {
				return;
			}
			st->delivered = true;

			std::vector<MarketQuote> ordered;
			for (const auto &m : { u"MRKT"_q, u"Portals"_q, u"Tonnel"_q, u"Fragment"_q, u"Getgems"_q }) {
				if (const auto it = st->byMarket.find(m); it != st->byMarket.end()) {
					ordered.push_back(it->second);
				}
			}
			std::stable_sort(ordered.begin(), ordered.end(), [](const MarketQuote &a, const MarketQuote &b) {
				if (a.available != b.available) {
					return a.available > b.available;
				}
				if (a.available && b.available) {
					return a.priceTon < b.priceTon;
				}
				return false;
			});

			for (const auto &q : ordered) {
				if (q.available && q.priceTon > 0.) {
					st->result.bestTon = q.priceTon;
					st->result.bestMarket = q.market;
					break;
				}
			}
			// Fallback to Thermos collection floor if individual market queries returned empty.
			if (st->result.bestTon <= 0. && resolved.globalFloorTon > 0. && trimmedModel.isEmpty()) {
				st->result.bestTon = resolved.globalFloorTon;
				st->result.bestMarket = u"MRKT / Portals"_q;
			}
			st->result.quotes = std::move(ordered);
			if (st->result.bestTon <= 0.) {
				st->result.error = Tr(
					"No active listings found for this gift right now.",
					"Активные лоты для этого подарка сейчас не найдены.");
			} else {
				GiftCache()[st->cacheKey] = { st->result, QDateTime::currentMSecsSinceEpoch() };
			}
			st->done(st->result);
		};

		// 6 parallel tasks: TON rate + MRKT + Portals(Thermos) + Tonnel + Getgems + Portals(Direct) + Fragment = 7
		st->pending = 7;

		// 1. Live TON/USD/RUB rate
		FetchTonRate([=](double usd, double rub) {
			st->result.tonUsd = usd;
			st->result.tonRub = rub;
			finishOne();
		});

		// 2-5. Thermos per-marketplace exact floor (MRKT, PORTALS, TONNEL, GETGEMS)
		const auto queryThermosMarket = [=](const QString &apiMarket, const QString &displayName) {
			QJsonObject body;
			body.insert(u"page"_q, 1);
			body.insert(u"per_page"_q, 1);
			body.insert(u"ordering"_q, u"PRICE_ASC"_q);
			body.insert(u"collections"_q, QJsonArray{ resolved.name });
			body.insert(u"markets"_q, QJsonArray{ apiMarket });
			if (!trimmedModel.isEmpty()) {
				body.insert(u"models"_q, QJsonArray{ trimmedModel });
			}
			SafePostJson(
				QUrl(u"https://proxy.thermos.gifts/api/v1/gifts"_q),
				body,
				[=](QByteArray data, int status, QString) {
					if (status >= 200 && status < 300) {
						const auto items = QJsonDocument::fromJson(data)
							.object()
							.value(u"items"_q).toArray();
						if (!items.isEmpty()) {
							const auto it = items.first().toObject();
							const auto nano = it.value(u"price"_q).toString().toDouble();
							const auto priceTon = nano / 1e9;
							if (priceTon > 0.) {
								auto &slot = st->byMarket[displayName];
								if (!slot.available || priceTon < slot.priceTon) {
									slot.available = true;
									slot.priceTon = priceTon;
									const auto mdl = it.value(u"model"_q).toObject().value(u"name"_q).toString();
									const auto num = it.value(u"number"_q).toInt();
									if (!mdl.isEmpty() && num > 0) {
										slot.detail = u"#"_q + QString::number(num) + u" • "_q + mdl;
									}
								}
							}
						}
					}
					finishOne();
				});
		};

		queryThermosMarket(u"MRKT"_q, u"MRKT"_q);
		queryThermosMarket(u"PORTALS"_q, u"Portals"_q);
		queryThermosMarket(u"TONNEL"_q, u"Tonnel"_q);
		queryThermosMarket(u"GETGEMS"_q, u"Getgems"_q);

		// 6. Portals direct public collection stats (volume, listed count, fallback floor)
		QUrl portalsUrl(u"https://portal-market.com/api/collections"_q);
		QUrlQuery pq;
		pq.addQueryItem(u"search"_q, resolved.name);
		pq.addQueryItem(u"limit"_q, u"5"_q);
		portalsUrl.setQuery(pq);
		SafeGet(portalsUrl, [=](QByteArray data, int status, QString) {
			if (status >= 200 && status < 300) {
				const auto cols = QJsonDocument::fromJson(data)
					.object()
					.value(u"collections"_q).toArray();
				for (const auto &v : cols) {
					const auto obj = v.toObject();
					const auto cname = obj.value(u"name"_q).toString();
					const auto shortName = obj.value(u"short_name"_q).toString();
					if (NormalizeKey(cname) == resolved.slug || NormalizeKey(shortName) == resolved.slug || cols.size() == 1) {
						const auto floorTon = ParseNumberString(obj.value(u"floor_price"_q).toString());
						const auto listed = obj.value(u"listed_count"_q).toInt(0);
						const auto dayVol = ParseNumberString(obj.value(u"day_volume"_q).toString());
						auto &slot = st->byMarket[u"Portals"_q];
						if (trimmedModel.isEmpty() && floorTon > 0. && (!slot.available || floorTon < slot.priceTon)) {
							slot.available = true;
							slot.priceTon = floorTon;
						}
						if (listed > 0 || dayVol > 0.) {
							QStringList extra;
							if (listed > 0) {
								extra.push_back(QString::number(listed) + Tr(" listed", " лотов"));
							}
							if (dayVol > 0.) {
								extra.push_back(Tr("24h vol ", "24ч: ") + FormatTon(dayVol));
							}
							if (slot.detail.isEmpty()) {
								slot.detail = extra.join(u" • "_q);
							}
						}
						break;
					}
				}
			}
			finishOne();
		});

		// 7. Fragment direct gift floor
		if (!resolved.slug.isEmpty() && trimmedModel.isEmpty()) {
			const auto fragUrl = QUrl(
				u"https://fragment.com/gifts/"_q + resolved.slug + u"?sort=price_asc&filter=sale"_q);
			SafeGet(fragUrl, [=](QByteArray data, int status, QString) {
				if (status >= 200 && status < 300) {
					const auto html = QString::fromUtf8(data);
					const auto m = QRegularExpression(
						uR"(icon-ton[^>]*>([0-9][0-9,\.]*)<)"_q
					).match(html);
					if (m.hasMatch()) {
						const auto floorTon = ParseNumberString(m.captured(1));
						if (floorTon > 0.) {
							auto &slot = st->byMarket[u"Fragment"_q];
							slot.available = true;
							slot.priceTon = floorTon;
							slot.detail = Tr("Direct Fragment listing", "Прямой лот на Fragment");
						}
					}
				}
				finishOne();
			});
		} else {
			finishOne();
		}
	});
}

void FetchUsernameFloor(
		const QString &rawUsername,
		Fn<void(UsernameFloorResult)> done) {
	const auto username = CleanUsername(rawUsername);
	static const QRegularExpression validUser(uR"(^[a-z][a-z0-9_]{3,31}$)"_q);
	if (!validUser.match(username).hasMatch()) {
		UsernameFloorResult res;
		res.username = username;
		res.error = Tr(
			"Enter a valid Telegram @username (4–32 Latin letters, digits, or _).",
			"Введите корректный @username (4–32 латинских символа, цифры или _).");
		done(std::move(res));
		return;
	}

	struct State {
		UsernameFloorResult result;
		int pending = 2;
		bool delivered = false;
		Fn<void(UsernameFloorResult)> done;
	};
	const auto st = std::make_shared<State>();
	st->result.username = username;
	st->done = done;

	const auto finishOne = [=] {
		if (--st->pending > 0 || st->delivered) {
			return;
		}
		st->delivered = true;

		// Build Fragment + secondary marketplace quick-open rows.
		MarketQuote frag;
		frag.market = u"Fragment"_q;
		frag.openUrl = u"https://fragment.com/username/"_q + username;
		frag.priceTon = st->result.priceTon;
		frag.available = (st->result.priceTon > 0.);
		frag.detail = st->result.status;
		st->result.quotes.push_back(std::move(frag));

		for (const auto &[name, url] : std::vector<std::pair<QString, QString>>{
			{ u"MRKT"_q, u"https://t.me/mrkt"_q },
			{ u"Portals"_q, u"https://t.me/portals"_q },
			{ u"Tonnel"_q, u"https://t.me/tonnel_network_bot"_q },
		}) {
			MarketQuote q;
			q.market = name;
			q.openUrl = url;
			q.detail = Tr("Open marketplace in Telegram", "Открыть маркет в Telegram");
			st->result.quotes.push_back(std::move(q));
		}

		st->done(st->result);
	};

	FetchTonRate([=](double usd, double rub) {
		st->result.tonUsd = usd;
		st->result.tonRub = rub;
		finishOne();
	});

	SafeGet(
		QUrl(u"https://fragment.com/username/"_q + username),
		[=](QByteArray data, int status, QString err) {
			if (status >= 200 && status < 300) {
				const auto html = QString::fromUtf8(data);
				const auto statusMatch = QRegularExpression(
					uR"(tm-section-header-status[^>]*>([^<]+)<)"_q
				).match(html);
				const auto rawStatus = statusMatch.hasMatch()
					? statusMatch.captured(1).trimmed()
					: QString();
				st->result.status = LocalizeFragmentStatus(rawStatus);

				const auto priceMatch = QRegularExpression(
					uR"(tm-value[^>]*icon-ton[^>]*>([0-9][0-9,\.]*)<)"_q
				).match(html);
				if (priceMatch.hasMatch()) {
					const auto val = ParseNumberString(priceMatch.captured(1));
					// Filter out unrelated tiny UI counters when status is simply "Taken" without sale.
					const auto lowerStatus = rawStatus.toLower();
					const auto isTradeStatus = lowerStatus.contains(u"sale"_q)
						|| lowerStatus.contains(u"auction"_q)
						|| lowerStatus.contains(u"sold"_q)
						|| lowerStatus.contains(u"available"_q);
					if (val > 0. && (isTradeStatus || val >= 10.)) {
						st->result.priceTon = val;
					}
				}
			} else {
				st->result.error = Tr("Could not reach Fragment.", "Не удалось получить данные Fragment.");
			}
			finishOne();
		});
}

void ShowFloorFinderBox(
		std::shared_ptr<Ui::Show> show,
		const QString &initialQuery,
		const QString &initialModel) {
	if (!show) {
		return;
	}
	show->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			"NFT Gifts & @Usernames Floor",
			"Флор NFT-подарков и @юзернеймов")));

		const auto content = box->verticalLayout();
		Ui::AddSubsectionTitle(
			content,
			rpl::single(Tr(
				"MRKT • Portals • Tonnel • Fragment",
				"MRKT • Portals • Tonnel • Fragment")));

		const auto queryField = content->add(
			object_ptr<Ui::InputField>(
				content,
				st::defaultInputField,
				rpl::single(Tr(
					"Gift name (Plush Pepe) or @username",
					"Подарок (Plush Pepe) или @username")),
				initialQuery),
			st::boxRowPadding);

		const auto modelField = content->add(
			object_ptr<Ui::InputField>(
				content,
				st::defaultInputField,
				rpl::single(Tr(
					"Model (optional, e.g. Sunset)",
					"Модель (необязательно, напр. Sunset)")),
				initialModel),
			st::boxRowPadding);

		const auto statusLabel = content->add(
			object_ptr<Ui::FlatLabel>(
				content,
				Tr(
					"Enter an NFT gift collection or @username to compare live floor prices.",
					"Введите название NFT-подарка или @username для поиска лучшего флора."),
				st::boxDividerLabel),
			st::boxRowPadding);

		const auto resultsBox = content->add(
			object_ptr<Ui::VerticalLayout>(content),
			st::boxRowPadding);

		const auto weakBox = base::make_weak(box.get());
		const auto weakResults = base::make_weak(resultsBox);
		const auto weakStatus = base::make_weak(statusLabel);

		const auto clearResults = [=] {
			if (const auto r = weakResults.get()) {
				while (r->count() > 0) {
					delete r->widgetAt(0);
				}
			}
		};

		const auto runSearch = [=] {
			const auto raw = queryField->getLastText().trimmed();
			const auto mdl = modelField->getLastText().trimmed();
			if (raw.isEmpty()) {
				if (const auto s = weakStatus.get()) {
					s->setText(Tr(
						"Enter a gift name (e.g. Plush Pepe) or @username.",
						"Введите название подарка (напр. Plush Pepe) или @username."));
				}
				return;
			}
			clearResults();
			if (const auto s = weakStatus.get()) {
				s->setText(Tr("Fetching live floor prices...", "Загружаем актуальный флор с MRKT, Portals, Tonnel, Fragment..."));
			}

			const auto isUsername = raw.startsWith('@')
				|| raw.startsWith(u"t.me/"_q, Qt::CaseInsensitive)
				|| raw.startsWith(u"https://t.me/"_q, Qt::CaseInsensitive)
				|| raw.startsWith(u"https://fragment.com/username/"_q, Qt::CaseInsensitive);

			if (isUsername) {
				FetchUsernameFloor(raw, [=](UsernameFloorResult res) {
					const auto r = weakResults.get();
					const auto s = weakStatus.get();
					if (!r || !s || !weakBox.get()) {
						return;
					}
					clearResults();
					if (!res.error.isEmpty()) {
						s->setText(res.error);
						return;
					}
					s->setText(u"@"_q + res.username + u" — "_q + res.status);

					const auto priceStr = (res.priceTon > 0.)
						? FormatTon(res.priceTon)
						: res.status;
					const auto fiatStr = FormatFiat(res.priceTon, res.tonUsd, res.tonRub);
					r->add(object_ptr<FloorCardWidget>(
						r,
						u"@"_q + res.username,
						res.status + Tr(" • Fragment", " • Fragment"),
						priceStr,
						fiatStr,
						true,
						u"https://fragment.com/username/"_q + res.username));

					for (const auto &q : res.quotes) {
						if (q.market == u"Fragment"_q) {
							continue;
						}
						r->add(object_ptr<FloorCardWidget>(
							r,
							q.market,
							q.detail,
							Tr("Open →", "Открыть →"),
							QString(),
							false,
							q.openUrl));
					}
					r->resizeToWidth(r->width());
				});
				return;
			}

			FetchGiftFloor(raw, mdl, [=](GiftFloorResult res) {
				const auto r = weakResults.get();
				const auto s = weakStatus.get();
				if (!r || !s || !weakBox.get()) {
					return;
				}
				clearResults();
				if (!res.error.isEmpty() && res.bestTon <= 0.) {
					s->setText(res.error);
				} else {
					const auto head = res.collection
						+ (res.model.isEmpty() ? QString() : (u" • "_q + res.model));
					s->setText(head);
				}

				if (res.bestTon > 0.) {
					r->add(object_ptr<FloorCardWidget>(
						r,
						Tr("Best floor: ", "Лучший флор: ") + res.bestMarket,
						res.collection + (res.model.isEmpty() ? QString() : (u" ("_q + res.model + u")"_q)),
						FormatTon(res.bestTon),
						FormatFiat(res.bestTon, res.tonUsd, res.tonRub),
						true,
						MarketplaceDeepLink(res.bestMarket, res.slug)));
				}

				for (const auto &q : res.quotes) {
					const auto pText = q.available
						? FormatTon(q.priceTon)
						: Tr("No lots", "Нет лотов");
					const auto fText = q.available
						? FormatFiat(q.priceTon, res.tonUsd, res.tonRub)
						: Tr("Open →", "Открыть →");
					const auto sub = q.detail.isEmpty()
						? (q.available
							? Tr("Click to open marketplace", "Нажмите чтобы открыть")
							: Tr("Not listed or requires Mini App", "Нет в выдаче • открыть маркет"))
						: q.detail;
					r->add(object_ptr<FloorCardWidget>(
						r,
						q.market,
						sub,
						pText,
						fText,
						false,
						q.openUrl));
				}
				r->resizeToWidth(r->width());
			});
		};

		queryField->submits() | rpl::on_next([=](auto) { runSearch(); }, queryField->lifetime());
		modelField->submits() | rpl::on_next([=](auto) { runSearch(); }, modelField->lifetime());

		box->addButton(
			rpl::single(Tr("Check Floor", "Найти флор")),
			runSearch);
		box->addButton(
			rpl::single(Tr("Close", "Закрыть")),
			[=] { box->closeBox(); });

		if (!initialQuery.trimmed().isEmpty()) {
			runSearch();
		}
	}));
}

void ShowFloorFinderBox(
		not_null<Window::SessionController*> controller,
		const QString &initialQuery,
		const QString &initialModel) {
	ShowFloorFinderBox(controller->uiShow(), initialQuery, initialModel);
}

} // namespace HoursGram::Market
