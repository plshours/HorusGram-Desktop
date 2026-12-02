// This is the source code of HorusGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
#pragma once

#include "base/unique_qptr.h"
#include "ui/effects/animations.h"
#include "ui/rp_widget.h"

class PeerData;

namespace Ui {
class PopupMenu;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace HoursGram::Chats {

// Chats as tabs of a browser, in a strip above the whole window. Every chat
// that is opened gets a tab, the oldest ones go when there are too many,
// and pinned tabs stay until they are closed.
[[nodiscard]] bool TabsEnabled();
[[nodiscard]] rpl::producer<bool> TabsEnabledValue();
void SetTabsEnabled(bool enabled);

[[nodiscard]] int TabsHeight();

class TabsBar final : public Ui::RpWidget {
public:
	TabsBar(
		not_null<QWidget*> parent,
		not_null<QWidget*> main,
		not_null<Window::SessionController*> controller);
	~TabsBar();

	// Shown while the main widget is shown and the tabs are on.
	[[nodiscard]] bool wanted() const;
	[[nodiscard]] rpl::producer<> wantedChanges() const;

protected:
	bool eventFilter(QObject *o, QEvent *e) override;
	void paintEvent(QPaintEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseReleaseEvent(QMouseEvent *e) override;
	void leaveEventHook(QEvent *e) override;
	void contextMenuEvent(QContextMenuEvent *e) override;
	void wheelEvent(QWheelEvent *e) override;

private:
	struct Tab;

	void opened(not_null<PeerData*> peer);
	void activate(int index);
	void close(int index);
	void togglePinned(int index);
	void closeOthers(int index);
	void layoutTabs();
	void save();
	void load();
	[[nodiscard]] int tabAt(QPoint point) const;
	[[nodiscard]] bool overClose(int index, QPoint point) const;
	[[nodiscard]] QRect closeRect(int index) const;
	[[nodiscard]] QRect tabShape(int index) const;
	[[nodiscard]] QRect pillRect() const;
	void startPillAnimation(QRect from);

	const not_null<QWidget*> _main;
	const not_null<Window::SessionController*> _controller;
	std::vector<Tab> _tabs;
	PeerData *_active = nullptr;
	int _over = -1;
	bool _overClose = false;
	int _pressed = -1;
	int _scroll = 0;
	rpl::event_stream<> _wantedChanges;
	base::unique_qptr<Ui::PopupMenu> _menu;
	// The pill of the active tab moves to the tab chosen.
	Ui::Animations::Simple _pillAnimation;
	QRect _pillFrom;



};

} // namespace HoursGram::Chats
