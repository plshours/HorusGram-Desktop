// This is the source code of HorusGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
#pragma once

#include "base/weak_ptr.h"

class PeerData;
class UserData;

namespace style {
struct FlatLabel;
} // namespace style

namespace Data {
class PhotoMedia;
class DocumentMedia;
} // namespace Data

namespace Window {
class SessionController;
} // namespace Window

namespace HoursGram::Customization {

class MediaLoop;

// A profile of one's own look, seen by everyone with HorusGram: a frame
// around the photo, a font of the name and a banner behind them. There is
// no server of our own, so the choice travels in the bio, written with
// characters that are never drawn: other apps show the bio as it was,
// HorusGram reads them. The banner is a post with a photo or a video in
// the personal channel of the profile, the bio keeps only its number.
struct ProfileStyle {
	int frame = 0;
	int font = 0;
	// Colors of a frame of one's own, 0xRGB each.
	int color1 = 0;
	int color2 = 0;
	int64 banner = 0;

	[[nodiscard]] bool empty() const {
		return !frame && !font && !banner;
	}
	friend inline bool operator==(
		const ProfileStyle &,
		const ProfileStyle &) = default;
};

[[nodiscard]] ProfileStyle ProfileStyleFromAbout(const QString &about);
[[nodiscard]] ProfileStyle ProfileStyleOf(not_null<PeerData*> peer);
[[nodiscard]] QString StripProfileStyle(const QString &about);

// Same invisible bio transport as the profile banner: stores only the post
// ID inside the user's personal channel holding their t.me/nft/... gift links.
[[nodiscard]] int64 GiftsPostFromAbout(const QString &about);
[[nodiscard]] int64 GiftsPostOf(not_null<PeerData*> peer);
[[nodiscard]] QString EncodeGiftsPost(int64 postId);
[[nodiscard]] QString ReplaceGiftsPostInBio(const QString &about, int64 postId);

// The frame goes around the photo in the profile, the font is for the name
// above it.
void PaintProfileFrame(
	QPainter &p,
	const QRect &userpic,
	const ProfileStyle &style);
[[nodiscard]] const style::FlatLabel &ProfileTitleStyle(
	not_null<PeerData*> peer,
	const style::FlatLabel &base);

// The banner covers the top of the profile, darker to the bottom so the
// name stays readable.
void PaintProfileBanner(
	QPainter &p,
	const QRect &rect,
	const QImage &image,
	int radius);

// Finds the post of the banner and keeps its picture, or plays its video.
class ProfileBanner final : public base::has_weak_ptr {
public:
	explicit ProfileBanner(not_null<UserData*> user);
	~ProfileBanner();

	[[nodiscard]] const QImage &frame() const;
	[[nodiscard]] rpl::producer<> updates() const;

private:
	void refresh();
	void resolve();
	void loadFrom(FullMsgId itemId);
	void check();
	void play(const QString &path);

	const not_null<UserData*> _user;
	ChannelId _channelId = 0;
	int64 _msgId = 0;
	FullMsgId _itemId;
	std::shared_ptr<Data::PhotoMedia> _photo;
	std::shared_ptr<Data::DocumentMedia> _document;
	QImage _still;
	std::unique_ptr<MediaLoop> _loop;
	rpl::event_stream<> _updates;
	rpl::lifetime _loading;
	rpl::lifetime _lifetime;

};

void ShowProfileStyleBox(not_null<Window::SessionController*> controller);

} // namespace HoursGram::Customization
