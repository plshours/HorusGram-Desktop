// This is the source code of HorusGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
#include "hoursgram/chats/ghost_chats.h"

#include "base/flat_map.h"
#include "base/flat_set.h"
#include "base/weak_ptr.h"
#include "data/data_peer.h"
#include "hoursgram/music/music_common.h"
#include "main/main_session.h"
#include "settings.h"
#include "ui/widgets/menu/menu_add_action_callback.h"
#include "window/window_session_controller.h"
#include "styles/style_ayu_icons.h"

#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>

namespace HoursGram::Chats {
namespace {

using HoursGram::Music::Tr;

struct State {
	bool loaded = false;
	base::flat_map<uint64, base::flat_set<uint64>> chats;
};

[[nodiscard]] State &Get() {
	static auto result = State();
	return result;
}

[[nodiscard]] QString Path() {
	return cWorkingDir() + u"tdata/hoursgram_ghost.json"_q;
}

void Load() {
	auto &state = Get();
	if (state.loaded) {
		return;
	}
	state.loaded = true;
	auto file = QFile(Path());
	if (file.size() > 4 * 1024 * 1024 || !file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto root = QJsonDocument::fromJson(file.readAll()).object();
	const auto chats = root.value(u"chats"_q).toObject();
	for (auto i = chats.begin(); i != chats.end(); ++i) {
		auto &peers = state.chats[i.key().toULongLong()];
		for (const auto &value : i.value().toArray()) {
			peers.emplace(value.toString().toULongLong());
		}
	}
}

void Save() {
	const auto &state = Get();
	auto chats = QJsonObject();
	for (const auto &[account, peers] : state.chats) {
		auto list = QJsonArray();
		for (const auto peer : peers) {
			list.append(QString::number(peer));
		}
		if (!list.isEmpty()) {
			chats.insert(QString::number(account), list);
		}
	}
	auto root = QJsonObject();
	root.insert(u"chats"_q, chats);
	auto file = QFile(Path());
	if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
	}
}

[[nodiscard]] uint64 AccountOf(not_null<const PeerData*> peer) {
	return peer->session().userId().bare;
}

} // namespace

bool IsGhostChat(not_null<const PeerData*> peer) {
	Load();
	const auto &chats = Get().chats;
	const auto i = chats.find(AccountOf(peer));
	return (i != chats.end()) && i->second.contains(peer->id.value);
}

void SetGhostChat(not_null<PeerData*> peer, bool ghost) {
	Load();
	auto &peers = Get().chats[AccountOf(peer)];
	if (ghost) {
		peers.emplace(peer->id.value);
	} else {
		peers.remove(peer->id.value);
	}
	Save();
}

void AddGhostAction(
		not_null<PeerData*> peer,
		not_null<Window::SessionController*> controller,
		const Ui::Menu::MenuCallback &addAction) {
	if (peer->isSelf()) {
		return;
	}
	const auto ghost = IsGhostChat(peer);
	const auto weak = base::make_weak(controller);
	addAction(
		(ghost
			? Tr("Turn off ghost in this chat", "Выключить призрака в чате")
			: Tr("Ghost in this chat", "Призрак в этом чате")),
		[=] {
			SetGhostChat(peer, !ghost);
			if (const auto strong = weak.get()) {
				strong->showToast(ghost
					? Tr(
						"Reading and typing are shown in this chat again.",
						"В этом чате снова видно прочтение и набор текста.")
					: Tr(
						"In this chat reading and typing are not shown.",
						"В этом чате не видно, что вы читаете и печатаете."));
			}
		},
		&st::ayuGhostIcon);
}

} // namespace HoursGram::Chats
