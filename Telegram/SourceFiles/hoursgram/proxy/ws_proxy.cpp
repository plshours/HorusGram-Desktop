/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "hoursgram/proxy/ws_proxy.h"

#include "ayu/ayu_settings.h"
#include "base/random.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "core/core_settings_proxy.h"
#include "mtproto/mtproto_proxy_data.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QProcess>

namespace HoursGram::Proxy {
namespace {

constexpr auto kPort = uint32(1443);
constexpr auto kSecretBytes = 16;

// The secret of the proxy is made anew on every start. A fixed one, written
// in the source, let any program on this computer use the proxy.
[[nodiscard]] const QString &Secret() {
	static const auto result = [] {
		auto bytes = QByteArray(kSecretBytes, Qt::Uninitialized);
		base::RandomFill(bytes.data(), bytes.size());
		return QString::fromLatin1(bytes.toHex());
	}();
	return result;
}

#ifdef Q_OS_WIN
const auto kExeName = u"TgWsProxy_windows.exe"_q;
#elif defined(Q_OS_MAC)
const auto kExeName = u"TgWsProxy_macos"_q;
#else
const auto kExeName = u"TgWsProxy_linux"_q;
#endif

QProcess *ProcessInstance = nullptr;

[[nodiscard]] QString ExePath() {
	return QDir(QCoreApplication::applicationDirPath())
		.filePath(kExeName);
}

[[nodiscard]] MTP::ProxyData WsProxyData() {
	auto proxy = MTP::ProxyData();
	proxy.type = MTP::ProxyData::Type::Mtproto;
	proxy.host = u"127.0.0.1"_q;
	proxy.port = kPort;
	proxy.password = u"dd"_q + Secret();
	return proxy;
}

// Our proxy is told by its address: the secret differs from start to start.
[[nodiscard]] bool IsWsProxy(const MTP::ProxyData &proxy) {
	return (proxy.type == MTP::ProxyData::Type::Mtproto)
		&& (proxy.host == u"127.0.0.1"_q)
		&& (proxy.port == kPort);
}

// Removes the entries left by earlier starts and returns whether one of
// them was the proxy in use.
bool RemoveOldEntries() {
	auto &proxySettings = Core::App().settings().proxy();
	const auto wasCurrent = proxySettings.isEnabled()
		&& IsWsProxy(proxySettings.selected());
	auto stale = std::vector<MTP::ProxyData>();
	for (const auto &proxy : proxySettings.list()) {
		if (IsWsProxy(proxy)) {
			stale.push_back(proxy);
		}
	}
	for (const auto &proxy : stale) {
		[[maybe_unused]] const auto removed = proxySettings.removeFromList(
			proxy);
	}
	return wasCurrent;
}

// Earlier versions switched everyone to this proxy on every start. Where it
// is not used that leaves the client without a connection, so it is undone.
void ForgetProxy() {
	const auto current = RemoveOldEntries();
	if (current) {
		Core::App().setCurrentProxy(
			MTP::ProxyData(),
			MTP::ProxyData::Settings::System);
	}
	Core::App().saveSettingsDelayed();
}

void ConfigureProxy() {
	RemoveOldEntries();
	const auto proxy = WsProxyData();
	auto &proxySettings = Core::App().settings().proxy();
	proxySettings.addToList(proxy);
	Core::App().setCurrentProxy(proxy, MTP::ProxyData::Settings::Enabled);
}

} // namespace

void StartWsProxy() {
	if (ProcessInstance) {
		return;
	}
	const auto path = ExePath();
	if (!AyuSettings::getInstance().wsProxyAutostart()
		|| !QFile::exists(path)) {
		ForgetProxy();
		return;
	}
	// A proxy the user chose, or none at all, is left as it is: replacing it
	// would show the address of the user where they hid it.
	const auto &proxySettings = Core::App().settings().proxy();
	if (proxySettings.isDisabled()
		|| (proxySettings.isEnabled()
			&& !IsWsProxy(proxySettings.selected()))) {
		return;
	}

	auto *process = new QProcess();
	process->setProgram(path);
	process->setArguments({
		u"--host"_q, u"127.0.0.1"_q,
		u"--port"_q, QString::number(kPort),
		u"--secret"_q, Secret(),
	});
	process->setStandardOutputFile(QProcess::nullDevice());
	process->setStandardErrorFile(QProcess::nullDevice());
	process->start();
	if (!process->waitForStarted(3000)) {
		delete process;
		return;
	}
	ProcessInstance = process;
	ConfigureProxy();
}

void StopWsProxy() {
	if (!ProcessInstance) {
		return;
	}
	ProcessInstance->terminate();
	if (!ProcessInstance->waitForFinished(2000)) {
		ProcessInstance->kill();
		ProcessInstance->waitForFinished(1000);
	}
	delete ProcessInstance;
	ProcessInstance = nullptr;
}

} // namespace HoursGram::Proxy
