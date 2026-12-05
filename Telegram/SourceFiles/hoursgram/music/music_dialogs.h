/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <memory>

namespace Main {
class Session;
} // namespace Main

namespace Ui {
class Show;
} // namespace Ui

namespace HoursGram::Music {

void ShowImportPlaylistBox(
	std::shared_ptr<Ui::Show> show,
	not_null<Main::Session*> session,
	Fn<void(uint64 playlistId)> onCreated);

void ShowPlatformApisBox(std::shared_ptr<Ui::Show> show);

void ShowWaveMixerBox(
	std::shared_ptr<Ui::Show> show,
	not_null<Main::Session*> session);

} // namespace HoursGram::Music
