// This is the source code of HorusGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
#include "hoursgram/chats/chat_tabs.h"

#include "data/data_changes.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "dialogs/dialogs_key.h"
#include "hoursgram/music/music_common.h"
#include "main/main_session.h"
#include "settings.h"
#include "ui/painter.h"
#include "ui/ui_utility.h"
#include "ui/userpic_view.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_session_controller.h"
#include "styles/style_basic.h"
#include "styles/style_menu_icons.h"
#include "styles/style_widgets.h"

#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QSaveFile>
#include <QtGui/QtEvents>

namespace HoursGram::Chats {
namespace {

using HoursGram::Music::Tr;

constexpr auto kMaxTabs = 12;

struct Saved {
	uint64 peer = 0;
	bool pinned = false;
};

struct State {
	bool loaded = false;
	rpl::variable<bool> enabled = true;
	base::flat_map<uint64, std::vector<Saved>> accounts;
};

[[nodiscard]] State &Get() {
	static auto result = State();
	return result;
}

[[nodiscard]] QString Path() {
	return cWorkingDir() + u"tdata/hoursgram_tabs.json"_q;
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
	state.enabled = root.value(u"enabled"_q).toBool(true);
	const auto accounts = root.value(u"accounts"_q).toObject();
	for (auto i = accounts.begin(); i != accounts.end(); ++i) {
		auto &list = state.accounts[i.key().toULongLong()];
		for (const auto &value : i.value().toArray()) {
			const auto tab = value.toObject();
			const auto peer = tab.value(u"peer"_q).toString().toULongLong();
			if (peer && int(list.size()) < kMaxTabs * 2) {
				list.push_back({
					.peer = peer,
					.pinned = tab.value(u"pinned"_q).toBool(),
				});
			}
		}
	}
}

void Save() {
	const auto &state = Get();
	auto accounts = QJsonObject();
	for (const auto &[id, list] : state.accounts) {
		auto tabs = QJsonArray();
		for (const auto &tab : list) {
			auto value = QJsonObject();
			value.insert(u"peer"_q, QString::number(tab.peer));
			value.insert(u"pinned"_q, tab.pinned);
			tabs.append(value);
		}
		if (!tabs.isEmpty()) {
			accounts.insert(QString::number(id), tabs);
		}
	}
	auto root = QJsonObject();
	root.insert(u"enabled"_q, state.enabled.current());
	root.insert(u"accounts"_q, accounts);
	auto file = QSaveFile(Path());
	if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
		file.commit();
	}
}

[[nodiscard]] int Px(int value) {
	return style::ConvertScale(value);
}

constexpr auto kSwitchDuration = crl::time(240);
constexpr auto kPillDuration = crl::time(260);

// Lies over the chat while a tab is switched: the chat that was slides a
// little away and fades, the new one comes in from the side of its tab.
class SwitchOverlay final : public Ui::RpWidget {
public:
	SwitchOverlay(
		QWidget *parent,
		not_null<QWidget*> main,
		QPixmap was,
		bool toRight)
	: RpWidget(parent)
	, _main(main.get())
	, _was(std::move(was))
	, _toRight(toRight) {
		setAttribute(Qt::WA_TransparentForMouseEvents);
		setGeometry(main->geometry());
		show();
		raise();
	}

	void start() {
		const auto main = _main.data();
		if (!main) {
			deleteLater();
			return;
		}
		Ui::SendPendingMoveResizeEvents(main);
		setGeometry(main->geometry());
		_now = Ui::GrabWidget(main);
		_animation.start([=] {
			update();
			if (!_animation.animating()) {
				deleteLater();
			}
		}, 0., 1., kSwitchDuration, anim::easeOutCubic);
		update();
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		const auto progress = _animation.value(_now.isNull() ? 0. : 1.);
		const auto shift = width() / 10;
		const auto direction = _toRight ? 1 : -1;
		p.fillRect(e->rect(), st::windowBg);
		p.setOpacity(1. - progress);
		p.drawPixmap(-direction * int(shift * progress), 0, _was);
		if (!_now.isNull()) {
			p.setOpacity(progress);
			p.drawPixmap(direction * int(shift * (1. - progress)), 0, _now);
		}
	}

private:
	QPointer<QWidget> _main;
	const QPixmap _was;
	QPixmap _now;
	const bool _toRight = false;
	Ui::Animations::Simple _animation;

};

} // namespace

struct TabsBar::Tab {
	not_null<PeerData*> peer;
	Ui::PeerUserpicView userpic;
	bool pinned = false;
	uint64 used = 0;
	int left = 0;
	int width = 0;
};

bool TabsEnabled() {
	Load();
	return Get().enabled.current();
}

rpl::producer<bool> TabsEnabledValue() {
	Load();
	return Get().enabled.value();
}

void SetTabsEnabled(bool enabled) {
	Load();
	Get().enabled = enabled;
	Save();
}

int TabsHeight() {
	return Px(38);
}

TabsBar::TabsBar(
	not_null<QWidget*> parent,
	not_null<QWidget*> main,
	not_null<Window::SessionController*> controller)
: RpWidget(parent)
, _main(main)
, _controller(controller) {
	setMouseTracking(true);
	// The strip and the main widget never overlap, so it may lie under
	// everything: the layers and the previews stay above it.
	lower();
	_main->installEventFilter(this);
	QObject::connect(main.get(), &QObject::destroyed, this, [=] {
		deleteLater();
	});

	load();

	TabsEnabledValue(
	) | rpl::skip(1) | rpl::on_next([=] {
		_wantedChanges.fire({});
	}, lifetime());

	_controller->activeChatValue(
	) | rpl::on_next([=](Dialogs::Key key) {
		if (const auto peer = key.peer()) {
			opened(peer);
		} else {
			_active = nullptr;
			update();
		}
	}, lifetime());

	const auto session = &_controller->session();
	session->changes().peerUpdates(
		Data::PeerUpdate::Flag::Name | Data::PeerUpdate::Flag::Photo
	) | rpl::on_next([=] {
		layoutTabs();
	}, lifetime());
	session->downloaderTaskFinished(
	) | rpl::on_next([=] {
		update();
	}, lifetime());

	widthValue() | rpl::on_next([=] {
		layoutTabs();
	}, lifetime());
}

TabsBar::~TabsBar() = default;

bool TabsBar::wanted() const {
	return TabsEnabled() && !_main->isHidden();
}

rpl::producer<> TabsBar::wantedChanges() const {
	return _wantedChanges.events();
}

bool TabsBar::eventFilter(QObject *o, QEvent *e) {
	if (o == _main.get()
		&& (e->type() == QEvent::Show || e->type() == QEvent::Hide)) {
		_wantedChanges.fire({});
	}
	return RpWidget::eventFilter(o, e);
}

void TabsBar::load() {
	Load();
	const auto session = &_controller->session();
	const auto i = Get().accounts.find(session->userId().bare);
	if (i == end(Get().accounts)) {
		return;
	}
	auto used = uint64(0);
	for (const auto &saved : i->second) {
		const auto peerId = PeerId(saved.peer);
		if (!peerId) {
			continue;
		}
		const auto peer = session->data().peer(peerId);
		if (ranges::contains(_tabs, peer, &Tab::peer)) {
			continue;
		}
		_tabs.push_back({
			.peer = peer,
			.pinned = saved.pinned,
			.used = ++used,
		});
	}
	layoutTabs();
}

void TabsBar::save() {
	auto list = std::vector<Saved>();
	list.reserve(_tabs.size());
	for (const auto &tab : _tabs) {
		list.push_back({ .peer = tab.peer->id.value, .pinned = tab.pinned });
	}
	Get().accounts[_controller->session().userId().bare] = std::move(list);
	Save();
}

void TabsBar::opened(not_null<PeerData*> peer) {
	const auto pillWas = (_active != peer) ? pillRect() : QRect();
	_active = peer;
	auto used = uint64(0);
	for (const auto &tab : _tabs) {
		used = std::max(used, tab.used);
	}
	const auto i = ranges::find(_tabs, peer, &Tab::peer);
	if (i != end(_tabs)) {
		i->used = used + 1;
	} else {
		_tabs.push_back({ .peer = peer, .used = used + 1 });
		while (int(_tabs.size()) > kMaxTabs) {
			// The tab used longest ago goes, pinned ones and this one stay.
			auto oldest = end(_tabs);
			for (auto j = begin(_tabs); j != end(_tabs); ++j) {
				if (!j->pinned
					&& j->peer != peer
					&& (oldest == end(_tabs) || j->used < oldest->used)) {
					oldest = j;
				}
			}
			if (oldest == end(_tabs)) {
				break;
			}
			_tabs.erase(oldest);
		}
		save();
	}
	startPillAnimation(pillWas);
	layoutTabs();
	// Keeps the active tab in sight.
	const auto j = ranges::find(_tabs, peer, &Tab::peer);
	if (j != end(_tabs) && width() > 0) {
		const auto left = j->left + _scroll;
		const auto right = left + j->width;
		const auto padding = Px(8);
		if (j->left < padding) {
			_scroll = std::max(0, left - padding);
		} else if (j->left + j->width > width() - padding) {
			_scroll = right - width() + padding;
		}
		layoutTabs();
	}
}

void TabsBar::activate(int index) {
	if (index < 0 || index >= int(_tabs.size())) {
		return;
	}
	const auto peer = _tabs[index].peer;
	if (peer == _active) {
		return;
	}
	const auto was = int(ranges::find(_tabs, _active, [](const Tab &tab) {
		return tab.peer.get();
	}) - begin(_tabs));
	const auto smooth = !_main->isHidden()
		&& _main->width() > 0
		&& _main->height() > 0
		&& !anim::Disabled();
	const auto overlay = smooth
		? Ui::CreateChild<SwitchOverlay>(
			_main->parentWidget(),
			_main,
			Ui::GrabWidget(_main),
			(index > was))
		: nullptr;
	_controller->showPeerHistory(
		peer,
		Window::SectionShow(
			Window::SectionShow::Way::ClearStack,
			anim::type::instant));
	if (overlay) {
		overlay->start();
	}
}

void TabsBar::close(int index) {
	if (index < 0 || index >= int(_tabs.size())) {
		return;
	}
	const auto wasActive = (_tabs[index].peer == _active);
	_tabs.erase(begin(_tabs) + index);
	save();
	_over = -1;
	if (wasActive && !_tabs.empty()) {
		activate(std::min(index, int(_tabs.size()) - 1));
	}
	layoutTabs();
}

void TabsBar::togglePinned(int index) {
	if (index < 0 || index >= int(_tabs.size())) {
		return;
	}
	auto tab = std::move(_tabs[index]);
	_tabs.erase(begin(_tabs) + index);
	tab.pinned = !tab.pinned;
	// Pinned tabs stand first, like in a browser.
	const auto pinned = int(ranges::count(_tabs, true, &Tab::pinned));
	_tabs.insert(begin(_tabs) + pinned, std::move(tab));
	save();
	layoutTabs();
}

void TabsBar::closeOthers(int index) {
	if (index < 0 || index >= int(_tabs.size())) {
		return;
	}
	const auto keep = _tabs[index].peer;
	_tabs.erase(ranges::remove_if(_tabs, [&](const Tab &tab) {
		return !tab.pinned && tab.peer != keep;
	}), end(_tabs));
	save();
	_over = -1;
	activate(int(ranges::find(_tabs, keep, &Tab::peer) - begin(_tabs)));
	layoutTabs();
}

void TabsBar::layoutTabs() {
	const auto &font = st::semiboldFont;
	const auto padding = Px(8);
	const auto skip = Px(4);
	const auto userpic = Px(22);
	const auto close = Px(16);
	const auto minWidth = Px(96);
	const auto maxWidth = Px(200);
	auto full = padding;
	for (auto &tab : _tabs) {
		tab.width = tab.pinned
			? (padding * 2 + userpic)
			: std::clamp(
				padding * 3 + userpic + font->width(tab.peer->name()) + close,
				minWidth,
				maxWidth);
		full += tab.width + skip;
	}
	full += padding;
	_scroll = std::clamp(_scroll, 0, std::max(0, full - width()));
	auto left = padding - _scroll;
	for (auto &tab : _tabs) {
		tab.left = left;
		left += tab.width + skip;
	}
	update();
}

int TabsBar::tabAt(QPoint point) const {
	const auto top = Px(4);
	if (point.y() < top) {
		return -1;
	}
	for (auto i = 0; i != int(_tabs.size()); ++i) {
		const auto &tab = _tabs[i];
		if (point.x() >= tab.left && point.x() < tab.left + tab.width) {
			return i;
		}
	}
	return -1;
}

QRect TabsBar::closeRect(int index) const {
	const auto &tab = _tabs[index];
	const auto size = Px(18);
	const auto top = Px(4);
	return QRect(
		tab.left + tab.width - Px(8) - size,
		top + (height() - top - size) / 2,
		size,
		size);
}

QRect TabsBar::tabShape(int index) const {
	const auto &tab = _tabs[index];
	const auto top = Px(4);
	const auto radius = Px(10);
	return QRect(tab.left, top, tab.width, height() - top + radius);
}

QRect TabsBar::pillRect() const {
	const auto i = ranges::find(_tabs, _active, [](const Tab &tab) {
		return tab.peer.get();
	});
	if (i == end(_tabs)) {
		return QRect();
	}
	const auto target = tabShape(int(i - begin(_tabs)));
	const auto progress = _pillAnimation.value(1.);
	if (progress >= 1. || _pillFrom.isEmpty()) {
		return target;
	}
	const auto mix = [&](int from, int to) {
		return anim::interpolate(from, to, progress);
	};
	return QRect(
		mix(_pillFrom.x(), target.x()),
		target.y(),
		mix(_pillFrom.width(), target.width()),
		target.height());
}

void TabsBar::startPillAnimation(QRect from) {
	_pillFrom = from;
	if (from.isEmpty()) {
		return;
	}
	_pillAnimation.stop();
	_pillAnimation.start(
		[=] { update(); },
		0.,
		1.,
		kPillDuration,
		anim::easeOutCubic);
}

bool TabsBar::overClose(int index, QPoint point) const {
	return (index >= 0)
		&& (index < int(_tabs.size()))
		&& !_tabs[index].pinned
		&& closeRect(index).contains(point);
}

void TabsBar::paintEvent(QPaintEvent *e) {
	auto p = Painter(this);
	auto hq = PainterHighQualityEnabler(p);
	p.fillRect(rect(), st::windowBgOver);

	const auto top = Px(4);
	const auto radius = Px(10);
	const auto padding = Px(8);
	const auto userpic = Px(22);
	const auto &font = st::semiboldFont;
	if (_tabs.empty()) {
		p.setFont(st::normalFont);
		p.setPen(st::windowSubTextFg);
		p.drawText(
			rect().marginsRemoved({ padding * 2, 0, padding, 0 }),
			Tr(
				"Open a chat and it gets a tab here.",
				"Откройте чат, и он появится здесь вкладкой."),
			style::al_left);
		return;
	}
	if (const auto pill = pillRect(); !pill.isEmpty()) {
		p.setPen(Qt::NoPen);
		p.setBrush(st::windowBg);
		p.drawRoundedRect(pill, radius, radius);
	}
	for (auto i = 0; i != int(_tabs.size()); ++i) {
		auto &tab = _tabs[i];
		if (tab.left + tab.width < 0 || tab.left > width()) {
			continue;
		}
		const auto active = (tab.peer == _active);
		const auto over = (i == _over);
		if (over && !active) {
			p.setPen(Qt::NoPen);
			p.setBrush(st::windowBg);
			p.setOpacity(0.55);
			p.drawRoundedRect(tabShape(i), radius, radius);
			p.setOpacity(1.);
		}
		const auto y = top + (height() - top - userpic) / 2;
		tab.peer->paintUserpic(
			p,
			tab.userpic,
			tab.left + padding,
			y,
			userpic);
		if (tab.pinned) {
			continue;
		}
		const auto textLeft = tab.left + padding * 2 + userpic;
		const auto textRight = closeRect(i).x() - Px(4);
		const auto available = std::max(0, textRight - textLeft);
		p.setFont(font);
		p.setPen(active ? st::windowFg : st::windowSubTextFg);
		p.drawText(
			textLeft,
			top + (height() - top - font->height) / 2 + font->ascent,
			font->elided(tab.peer->name(), available));
		if (active || over) {
			const auto close = closeRect(i);
			if (over && _overClose) {
				p.setPen(Qt::NoPen);
				p.setBrush(st::windowBgOver);
				p.drawEllipse(close);
			}
			const auto inner = close.marginsRemoved(
				{ Px(5), Px(5), Px(5), Px(5) });
			p.setPen(QPen(st::windowSubTextFg->c, Px(2) / 1.5));
			p.drawLine(inner.topLeft(), inner.bottomRight());
			p.drawLine(inner.topRight(), inner.bottomLeft());
		}
	}
}

void TabsBar::mouseMoveEvent(QMouseEvent *e) {
	const auto point = e->pos();
	const auto over = tabAt(point);
	const auto onClose = overClose(over, point);
	if (_over != over || _overClose != onClose) {
		_over = over;
		_overClose = onClose;
		setCursor((over >= 0) ? style::cur_pointer : style::cur_default);
		update();
	}
}

void TabsBar::mousePressEvent(QMouseEvent *e) {
	_pressed = tabAt(e->pos());
}

void TabsBar::mouseReleaseEvent(QMouseEvent *e) {
	const auto pressed = std::exchange(_pressed, -1);
	const auto index = tabAt(e->pos());
	if (pressed < 0 || pressed != index) {
		return;
	}
	if (e->button() == Qt::MiddleButton
		|| (e->button() == Qt::LeftButton && overClose(index, e->pos()))) {
		close(index);
	} else if (e->button() == Qt::LeftButton) {
		activate(index);
	}
}

void TabsBar::leaveEventHook(QEvent *e) {
	if (_over >= 0) {
		_over = -1;
		_overClose = false;
		setCursor(style::cur_default);
		update();
	}
}

void TabsBar::wheelEvent(QWheelEvent *e) {
	const auto delta = e->angleDelta();
	const auto shift = (std::abs(delta.x()) > std::abs(delta.y()))
		? delta.x()
		: delta.y();
	_scroll -= shift / 2;
	layoutTabs();
}

void TabsBar::contextMenuEvent(QContextMenuEvent *e) {
	const auto index = tabAt(e->pos());
	_menu = base::make_unique_q<Ui::PopupMenu>(
		this,
		st::popupMenuWithIcons);
	if (index >= 0) {
		const auto pinned = _tabs[index].pinned;
		const auto peer = _tabs[index].peer;
		const auto find = [=] {
			return int(ranges::find(_tabs, peer, &Tab::peer) - begin(_tabs));
		};
		_menu->addAction(
			pinned ? Tr("Unpin the tab", "Открепить вкладку")
				: Tr("Pin the tab", "Закрепить вкладку"),
			[=] { togglePinned(find()); },
			pinned ? &st::menuIconUnpin : &st::menuIconPin);
		_menu->addAction(
			Tr("Close the tab", "Закрыть вкладку"),
			[=] { close(find()); },
			&st::menuIconCancel);
		_menu->addAction(
			Tr("Close other tabs", "Закрыть другие вкладки"),
			[=] { closeOthers(find()); },
			&st::menuIconRemove);
		_menu->addSeparator();
	}
	_menu->addAction(
		Tr("Turn off the tabs", "Выключить вкладки"),
		[=] { SetTabsEnabled(false); },
		&st::menuIconBlock);
	_menu->popup(e->globalPos());
}

} // namespace HoursGram::Chats
