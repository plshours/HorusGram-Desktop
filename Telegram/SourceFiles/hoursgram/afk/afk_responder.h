/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <QtCore/QString>
#include <memory>

class HistoryItem;

namespace Ui {
class Show;
} // namespace Ui

namespace HoursGram::Afk {

struct Config {
	bool enabled = false;
	bool forceAfk = false;
	int idleMinutes = 15;
	int cooldownMinutes = 60;
	bool privateOnly = true;
	QString replyText = u"Привет! Сейчас я не у компьютера (неактивен {minutes} мин). Отвечу, как только вернусь."_q;
	QString excludedPeers; // comma-separated @usernames or numeric IDs
};

void StartActivityMonitor();
void NotifyUserActivity();

[[nodiscard]] Config CurrentConfig();
void SaveConfig(const Config &config);

[[nodiscard]] bool IsCurrentlyAfk();
[[nodiscard]] int IdleMinutes();

void HandleIncomingMessage(not_null<HistoryItem*> item);

void ShowSettingsBox(std::shared_ptr<Ui::Show> show);

} // namespace HoursGram::Afk
