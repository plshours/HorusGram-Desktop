// This is the source code of HorusGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
#pragma once

#include <QtCore/QString>
#include <memory>
#include <vector>

namespace Ui {
class Show;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace HoursGram::Market {

struct MarketQuote {
	QString market;
	double priceTon = 0.;
	QString detail;
	QString openUrl;
	bool available = false;
};

struct GiftFloorResult {
	QString collection;
	QString model;
	QString slug;
	double bestTon = 0.;
	QString bestMarket;
	double tonUsd = 0.;
	double tonRub = 0.;
	std::vector<MarketQuote> quotes;
	QString error;
};

struct UsernameFloorResult {
	QString username;
	QString status;
	double priceTon = 0.;
	double tonUsd = 0.;
	double tonRub = 0.;
	std::vector<MarketQuote> quotes;
	QString error;
};

void FetchGiftFloor(
	const QString &collectionQuery,
	const QString &modelQuery,
	Fn<void(GiftFloorResult)> done);

void FetchUsernameFloor(
	const QString &rawUsername,
	Fn<void(UsernameFloorResult)> done);

void ShowFloorFinderBox(
	std::shared_ptr<Ui::Show> show,
	const QString &initialQuery = QString(),
	const QString &initialModel = QString());

void ShowFloorFinderBox(
	not_null<Window::SessionController*> controller,
	const QString &initialQuery = QString(),
	const QString &initialModel = QString());

} // namespace HoursGram::Market
