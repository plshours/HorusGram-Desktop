/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "hoursgram/transcribe/voice_transcriber.h"

#include "core/application.h"
#include "lang/lang_instance.h"
#include "lang/lang_keys.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QProcess>
#include <QtCore/QSaveFile>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtNetwork/QHttpMultiPart>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

namespace HoursGram::Transcribe {
namespace {

constexpr auto kMaxAudioBytes = qint64(25) * 1024 * 1024;
constexpr auto kMaxResponseBytes = qint64(2) * 1024 * 1024;
constexpr auto kTimeoutMs = 60000;

[[nodiscard]] QString SanitizeUploadFileName(const QString &name) {
	QString out;
	out.reserve(name.size());
	for (const auto ch : name) {
		const auto c = ch.unicode();
		if ((c >= 'a' && c <= 'z')
			|| (c >= 'A' && c <= 'Z')
			|| (c >= '0' && c <= '9')
			|| c == '.'
			|| c == '_'
			|| c == '-') {
			out.append(ch);
		}
	}
	if (out.isEmpty() || out.startsWith('.')) {
		return u"voice.ogg"_q;
	}
	return out.left(64);
}

[[nodiscard]] QString ConfigPath() {
	return cWorkingDir() + u"tdata/hoursgram_transcribe.json"_q;
}

[[nodiscard]] QNetworkAccessManager &Net() {
	static auto *manager = new QNetworkAccessManager();
	return *manager;
}

[[nodiscard]] Config &CachedConfig() {
	static auto loaded = false;
	static auto cfg = Config();
	if (!loaded) {
		loaded = true;
		auto file = QFile(ConfigPath());
		if (file.open(QIODevice::ReadOnly)) {
			const auto root = QJsonDocument::fromJson(file.readAll()).object();
			cfg.enabled = root.value(u"enabled"_q).toBool(true);
			cfg.uploadBoost = root.value(u"uploadBoost"_q).toBool(true);
			const auto mode = root.value(u"mode"_q).toString().trimmed();
			if (mode == u"api"_q || mode == u"local"_q) {
				cfg.mode = mode;
			}
			const auto apiUrl = root.value(u"apiUrl"_q).toString().trimmed();
			if (!apiUrl.isEmpty()) {
				cfg.apiUrl = apiUrl;
			}
			cfg.apiKey = root.value(u"apiKey"_q).toString().trimmed();
			const auto model = root.value(u"model"_q).toString().trimmed();
			if (!model.isEmpty()) {
				cfg.model = model;
			}
			cfg.language = root.value(u"language"_q).toString().trimmed();
			cfg.localCommand = root.value(u"localCommand"_q).toString().trimmed();
		}
	}
	return cfg;
}

[[nodiscard]] bool IsAllowedApiUrl(const QUrl &url) {
	if (!url.isValid() || !url.userInfo().isEmpty()) {
		return false;
	}
	const auto scheme = url.scheme().toLower();
	const auto host = url.host().toLower();
	if (scheme == u"https"_q) {
		return !host.isEmpty();
	}
	if (scheme == u"http"_q) {
		return host == u"127.0.0.1"_q
			|| host == u"localhost"_q
			|| host == u"::1"_q;
	}
	return false;
}

void RunLocalWhisper(
		const Config &cfg,
		const QString &filePath,
		Fn<void(QString, QString)> done) {
	const auto cmdTemplate = cfg.localCommand.trimmed();
	if (cmdTemplate.isEmpty()) {
		done({}, u"Локальная команда Whisper не задана."_q);
		return;
	}
	auto args = QProcess::splitCommand(cmdTemplate);
	if (args.isEmpty()) {
		done({}, u"Некорректная команда Whisper."_q);
		return;
	}
	const auto safePath = QFileInfo(filePath).absoluteFilePath();
	auto substituted = false;
	for (auto &arg : args) {
		if (arg.contains(u"{file}"_q)) {
			arg.replace(u"{file}"_q, safePath);
			substituted = true;
		}
		if (arg.contains(u"{lang}"_q)) {
			arg.replace(u"{lang}"_q, cfg.language.isEmpty() ? u"auto"_q : cfg.language);
		}
	}
	if (!substituted) {
		args.push_back(safePath);
	}
	const auto program = args.takeFirst();
	auto *proc = new QProcess();
	auto finished = std::make_shared<bool>(false);
	auto *killTimer = new QTimer(proc);
	killTimer->setSingleShot(true);
	QObject::connect(killTimer, &QTimer::timeout, proc, [=] {
		if (*finished) {
			return;
		}
		*finished = true;
		proc->kill();
		proc->deleteLater();
		done({}, u"Превышено время ожидания локального Whisper."_q);
	});
	killTimer->start(kTimeoutMs);
	QObject::connect(
		proc,
		QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
		proc,
		[=](int exitCode, QProcess::ExitStatus status) {
			if (*finished) {
				return;
			}
			*finished = true;
			killTimer->stop();
			const auto out = QString::fromUtf8(proc->readAllStandardOutput()).trimmed();
			const auto err = QString::fromUtf8(proc->readAllStandardError()).trimmed();
			proc->deleteLater();
			if (status != QProcess::NormalExit || exitCode != 0) {
				done({}, err.isEmpty() ? u"Ошибка локального Whisper."_q : err.left(240));
				return;
			}
			if (!out.isEmpty()) {
				done(out, {});
				return;
			}
			// Some whisper binaries write <file>.txt alongside the audio.
			auto txtFile = QFile(safePath + u".txt"_q);
			if (txtFile.open(QIODevice::ReadOnly)) {
				const auto text = QString::fromUtf8(txtFile.read(kMaxResponseBytes)).trimmed();
				txtFile.close();
				txtFile.remove();
				done(text, text.isEmpty() ? u"Пустая расшифровка."_q : QString());
				return;
			}
			done({}, u"Пустая расшифровка."_q);
		});
	QObject::connect(
		proc,
		&QProcess::errorOccurred,
		proc,
		[=](QProcess::ProcessError) {
			if (*finished) {
				return;
			}
			*finished = true;
			killTimer->stop();
			const auto err = proc->errorString();
			proc->deleteLater();
			done({}, u"Не удалось запустить Whisper: "_q + err);
		});
	proc->start(program, args);
}

void RunHttpWhisper(
		const Config &cfg,
		const QString &filePath,
		Fn<void(QString, QString)> done) {
	const auto url = QUrl(cfg.apiUrl);
	if (!IsAllowedApiUrl(url)) {
		done({}, u"Недопустимый URL Whisper API (нужен https:// или localhost)."_q);
		return;
	}
	const auto isLocalHttp = (url.scheme().toLower() == u"http"_q);
	if (!isLocalHttp && cfg.apiKey.isEmpty()) {
		done(
			{},
			u"Добавьте бесплатный Groq / OpenAI Whisper API-ключ в Настройки → HorusGram → Расшифровка голосовых."_q);
		return;
	}

	auto file = QFile(filePath);
	if (!file.open(QIODevice::ReadOnly)) {
		done({}, u"Не удалось прочитать аудиофайл для расшифровки."_q);
		return;
	}
	if (file.size() <= 0 || file.size() > kMaxAudioBytes) {
		done({}, u"Файл слишком большой для API расшифровки (>25 МБ)."_q);
		return;
	}
	const auto bytes = file.readAll();
	file.close();

	auto *multiPart = new QHttpMultiPart(QHttpMultiPart::FormDataType);
	const auto safeName = SanitizeUploadFileName(QFileInfo(filePath).fileName());

	QHttpPart filePart;
	filePart.setHeader(
		QNetworkRequest::ContentDispositionHeader,
		QVariant(u"form-data; name=\"file\"; filename=\""_q + safeName + u"\""_q));
	filePart.setHeader(
		QNetworkRequest::ContentTypeHeader,
		QVariant(safeName.endsWith(u".mp4"_q, Qt::CaseInsensitive)
			? u"video/mp4"_q
			: u"audio/ogg"_q));
	filePart.setBody(bytes);
	multiPart->append(filePart);

	if (!cfg.model.isEmpty()) {
		QHttpPart modelPart;
		modelPart.setHeader(
			QNetworkRequest::ContentDispositionHeader,
			QVariant(u"form-data; name=\"model\""_q));
		modelPart.setBody(cfg.model.toUtf8());
		multiPart->append(modelPart);
	}

	QHttpPart formatPart;
	formatPart.setHeader(
		QNetworkRequest::ContentDispositionHeader,
		QVariant(u"form-data; name=\"response_format\""_q));
	formatPart.setBody(QByteArrayLiteral("json"));
	multiPart->append(formatPart);

	if (!cfg.language.isEmpty()) {
		QHttpPart langPart;
		langPart.setHeader(
			QNetworkRequest::ContentDispositionHeader,
			QVariant(u"form-data; name=\"language\""_q));
		langPart.setBody(cfg.language.toUtf8());
		multiPart->append(langPart);
	}

	auto request = QNetworkRequest(url);
	request.setTransferTimeout(kTimeoutMs);
	// Never forward Bearer API keys across HTTP redirects.
	request.setAttribute(
		QNetworkRequest::RedirectPolicyAttribute,
		QNetworkRequest::ManualRedirectPolicy);
	request.setRawHeader("User-Agent", "HorusGram Desktop");
	if (!cfg.apiKey.isEmpty()) {
		request.setRawHeader(
			"Authorization",
			QByteArrayLiteral("Bearer ") + cfg.apiKey.toUtf8());
	}

	auto *reply = Net().post(request, multiPart);
	reply->setReadBufferSize(kMaxResponseBytes + 1);
	multiPart->setParent(reply);

	QObject::connect(reply, &QNetworkReply::finished, reply, [=] {
		const auto status = reply->attribute(
			QNetworkRequest::HttpStatusCodeAttribute).toInt();
		const auto body = reply->read(kMaxResponseBytes + 1);
		const auto err = reply->error();
		const auto errStr = reply->errorString();
		reply->deleteLater();
		if (body.size() > kMaxResponseBytes) {
			done({}, u"Ответ сервера расшифровки слишком большой."_q);
			return;
		}

		if (err != QNetworkReply::NoError && status < 200) {
			done({}, u"Ошибка сети расшифровки: "_q + errStr);
			return;
		}
		const auto doc = QJsonDocument::fromJson(body);
		if (doc.isObject()) {
			const auto obj = doc.object();
			const auto text = obj.value(u"text"_q).toString().trimmed();
			if (!text.isEmpty()) {
				done(text, {});
				return;
			}
			const auto errObj = obj.value(u"error"_q).toObject();
			const auto msg = errObj.value(u"message"_q).toString().trimmed();
			if (!msg.isEmpty()) {
				done({}, msg.left(240));
				return;
			}
		}
		const auto plain = QString::fromUtf8(body).trimmed();
		if (status >= 200 && status < 300 && !plain.isEmpty()) {
			done(plain, {});
			return;
		}
		done({}, u"Сервер расшифровки вернул ошибку (HTTP "_q
			+ QString::number(status) + u")."_q);
	});
}

} // namespace

Config CurrentConfig() {
	return CachedConfig();
}

void SaveConfig(const Config &config) {
	CachedConfig() = config;
	QJsonObject root;
	root.insert(u"enabled"_q, config.enabled);
	root.insert(u"uploadBoost"_q, config.uploadBoost);
	root.insert(u"mode"_q, config.mode);
	root.insert(u"apiUrl"_q, config.apiUrl);
	root.insert(u"apiKey"_q, config.apiKey);
	root.insert(u"model"_q, config.model);
	root.insert(u"language"_q, config.language);
	root.insert(u"localCommand"_q, config.localCommand);

	const auto path = ConfigPath();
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

bool IsEnabled() {
	return CachedConfig().enabled;
}

bool UploadBoostEnabled() {
	return CachedConfig().uploadBoost;
}

bool HasProviderConfigured() {
	const auto &cfg = CachedConfig();
	if (!cfg.enabled) {
		return false;
	}
	if (cfg.mode == u"local"_q) {
		return !cfg.localCommand.isEmpty();
	}
	const auto url = QUrl(cfg.apiUrl);
	return !cfg.apiKey.isEmpty() || (url.scheme().toLower() == u"http"_q);
}

void TranscribeFile(
		const QString &filePath,
		Fn<void(QString text, QString error)> done) {
	const auto cfg = CachedConfig();
	if (!cfg.enabled) {
		done({}, u"Расшифровка HorusGram отключена."_q);
		return;
	}
	if (cfg.mode == u"local"_q) {
		RunLocalWhisper(cfg, filePath, std::move(done));
	} else {
		RunHttpWhisper(cfg, filePath, std::move(done));
	}
}

void ShowSettingsBox(std::shared_ptr<Ui::Show> show) {
	const auto usesRu = Lang::GetInstance().id().startsWith(u"ru"_q)
		|| Lang::GetInstance().baseId().startsWith(u"ru"_q);
	const auto trText = [=](const char *en, const char *ru) {
		return usesRu ? QString::fromUtf8(ru) : QString::fromUtf8(en);
	};
	show->showBox(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(trText(
			"Voice Transcription & File Boost",
			"Расшифровка голосовых и ускорение файлов")));
		box->setWidth(st::boxWideWidth);

		const auto cfg = CurrentConfig();
		const auto c = box->verticalLayout();

		const auto boostCb = c->add(
			object_ptr<Ui::Checkbox>(
				c,
				trText("Upload Speed Boost (2x session window, up to 12 streams)",
					"Ускорение отправки файлов (x2 окно, до 12 потоков)"),
				cfg.uploadBoost,
				st::defaultCheckbox),
			st::boxRowPadding);
		Ui::AddSkip(c);

		const auto enableCb = c->add(
			object_ptr<Ui::Checkbox>(
				c,
				trText("Enable unlimited voice & video-note transcription",
					"Включить безлимитную расшифровку голосовых и кружков"),
				cfg.enabled,
				st::defaultCheckbox),
			st::boxRowPadding);
		Ui::AddSkip(c);

		const auto localCb = c->add(
			object_ptr<Ui::Checkbox>(
				c,
				trText("Use local Whisper CLI instead of HTTP API",
					"Использовать локальный Whisper CLI вместо HTTP API"),
				cfg.mode == u"local"_q,
				st::defaultCheckbox),
			st::boxRowPadding);
		Ui::AddSkip(c);

		c->add(
			object_ptr<Ui::FlatLabel>(
				c,
				rpl::single(trText(
					"Whisper API URL (Groq free tier, OpenAI, or local whisper.cpp server):",
					"Whisper API URL (бесплатный Groq, OpenAI или локальный сервер):")),
				st::boxDividerLabel),
			st::boxRowPadding);
		const auto urlField = c->add(
			object_ptr<Ui::InputField>(
				c,
				st::defaultInputField,
				rpl::single(u"https://api.groq.com/openai/v1/audio/transcriptions"_q),
				cfg.apiUrl),
			st::boxRowPadding);
		Ui::AddSkip(c);

		c->add(
			object_ptr<Ui::FlatLabel>(
				c,
				rpl::single(trText("API Key (stored locally):", "API-ключ (хранится локально):")),
				st::boxDividerLabel),
			st::boxRowPadding);
		const auto keyField = c->add(
			object_ptr<Ui::InputField>(
				c,
				st::defaultInputField,
				rpl::single(u"gsk_... / sk-..."_q),
				cfg.apiKey),
			st::boxRowPadding);
		Ui::AddSkip(c);

		c->add(
			object_ptr<Ui::FlatLabel>(
				c,
				rpl::single(trText("Model & language (leave language empty for auto):",
					"Модель и язык (пустой язык = автоопределение):")),
				st::boxDividerLabel),
			st::boxRowPadding);
		const auto modelField = c->add(
			object_ptr<Ui::InputField>(
				c,
				st::defaultInputField,
				rpl::single(u"whisper-large-v3-turbo"_q),
				cfg.model),
			st::boxRowPadding);
		const auto langField = c->add(
			object_ptr<Ui::InputField>(
				c,
				st::defaultInputField,
				rpl::single(u"ru / en / auto"_q),
				cfg.language),
			st::boxRowPadding);
		Ui::AddSkip(c);

		c->add(
			object_ptr<Ui::FlatLabel>(
				c,
				rpl::single(trText("Local Whisper command (if local mode enabled):",
					"Команда локального Whisper (для локального режима):")),
				st::boxDividerLabel),
			st::boxRowPadding);
		const auto cmdField = c->add(
			object_ptr<Ui::InputField>(
				c,
				st::defaultInputField,
				rpl::single(u"whisper-cli -m ggml-base.bin -f {file} -nt"_q),
				cfg.localCommand),
			st::boxRowPadding);
		Ui::AddSkip(c);

		box->addButton(tr::lng_settings_save(), [=] {
			Config next;
			next.uploadBoost = boostCb->checked();
			next.enabled = enableCb->checked();
			next.mode = localCb->checked() ? u"local"_q : u"api"_q;
			next.apiUrl = urlField->getLastText().trimmed();
			next.apiKey = keyField->getLastText().trimmed();
			next.model = modelField->getLastText().trimmed();
			next.language = langField->getLastText().trimmed();
			next.localCommand = cmdField->getLastText().trimmed();
			if (next.apiUrl.isEmpty()) {
				next.apiUrl = u"https://api.groq.com/openai/v1/audio/transcriptions"_q;
			}
			if (next.model.isEmpty()) {
				next.model = u"whisper-large-v3-turbo"_q;
			}
			SaveConfig(next);
			show->showToast(trText("Settings saved", "Настройки сохранены"));
			box->closeBox();
		});
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
	}));
}

} // namespace HoursGram::Transcribe
