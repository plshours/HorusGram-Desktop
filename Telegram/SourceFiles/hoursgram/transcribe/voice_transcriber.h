/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <QtCore/QString>
#include <functional>
#include <memory>

namespace Ui {
class Show;
} // namespace Ui

namespace HoursGram::Transcribe {

struct Config {
	bool enabled = true;
	bool uploadBoost = true;
	// "api" = OpenAI / Groq / self-hosted Whisper HTTP API
	// "local" = local whisper / whisper-cli binary via QProcess
	QString mode = u"api"_q;
	QString apiUrl = u"https://api.groq.com/openai/v1/audio/transcriptions"_q;
	QString apiKey;
	QString model = u"whisper-large-v3-turbo"_q;
	QString language; // empty = auto-detect
	QString localCommand; // e.g. "whisper-cli -m ggml-base.bin -f {file} -nt"
};

[[nodiscard]] Config CurrentConfig();
void SaveConfig(const Config &config);

[[nodiscard]] bool IsEnabled();
[[nodiscard]] bool UploadBoostEnabled();
[[nodiscard]] bool HasProviderConfigured();

// Transcribes a local voice (.ogg) or round video (.mp4) file asynchronously.
// Calls `done(text, error)` on the Qt main thread.
void TranscribeFile(
	const QString &filePath,
	Fn<void(QString text, QString error)> done);

void ShowSettingsBox(std::shared_ptr<Ui::Show> show);

} // namespace HoursGram::Transcribe
