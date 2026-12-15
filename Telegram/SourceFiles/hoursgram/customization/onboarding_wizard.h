// This is the source code of HorusGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
#pragma once

#include "base/object_ptr.h"
#include "ui/effects/animations.h"
#include "ui/rp_widget.h"

namespace Window {
class SessionController;
} // namespace Window

namespace HoursGram::Customization {

// Animated Graphite onboarding wizard shown on the right pane right after
// signing into an account (or on demand from Appearance settings).
// Lets the user configure theme, profile look, sidebar icons, tabs,
// ghost mode, and anti-delete before smoothly transitioning into chats.
class OnboardingOverlay final : public Ui::RpWidget {
public:
	OnboardingOverlay(
		not_null<QWidget*> parent,
		not_null<Window::SessionController*> controller,
		Fn<void()> onFinished);

	void startEnterAnimation();
	void dismissAnimated();

protected:
	void paintEvent(QPaintEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;

private:
	void buildStep(int step, int direction);
	void updateCardGeometry();

	const not_null<Window::SessionController*> _controller;
	Fn<void()> _onFinished;

	int _step = 0;
	int _slideDirection = 1;
	bool _dismissing = false;
	QImage _logo;
	object_ptr<Ui::RpWidget> _card = { nullptr };
	Ui::Animations::Simple _appearAnim;
	Ui::Animations::Simple _stepAnim;
};

[[nodiscard]] bool ShouldShowOnboarding();
void RequestShowOnboarding(not_null<Window::SessionController*> controller);
[[nodiscard]] rpl::producer<Window::SessionController*> OnboardingRequests();

} // namespace HoursGram::Customization
