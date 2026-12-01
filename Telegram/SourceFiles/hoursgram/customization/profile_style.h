// This is the source code of HorusGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
#pragma once

class PeerData;

namespace style {
struct FlatLabel;
} // namespace style

namespace Window {
class SessionController;
} // namespace Window

namespace HoursGram::Customization {

// A profile of one's own look, seen by everyone with HorusGram: a frame
// around the photo and a font of the name. There is no server of our own,
// so the choice travels in the bio, written with characters that are
// never drawn: other apps show the bio as it was, HorusGram reads them.
struct ProfileStyle {
	int frame = 0;
	int font = 0;

	[[nodiscard]] bool empty() const {
		return !frame && !font;
	}
	friend inline bool operator==(
		const ProfileStyle &,
		const ProfileStyle &) = default;
};

[[nodiscard]] ProfileStyle ProfileStyleFromAbout(const QString &about);
[[nodiscard]] ProfileStyle ProfileStyleOf(not_null<PeerData*> peer);
[[nodiscard]] QString StripProfileStyle(const QString &about);

// The frame goes around the photo in the profile, the font is for the name
// above it.
void PaintProfileFrame(QPainter &p, const QRect &userpic, int frame);
[[nodiscard]] const style::FlatLabel &ProfileTitleStyle(
	not_null<PeerData*> peer,
	const style::FlatLabel &base);

void ShowProfileStyleBox(not_null<Window::SessionController*> controller);

} // namespace HoursGram::Customization
