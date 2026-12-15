// This is the source code of HorusGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
#pragma once

#include "data/data_star_gift.h"

#include <QtCore/QString>
#include <memory>
#include <optional>
#include <vector>

class PeerData;

namespace Main {
class Session;
} // namespace Main

namespace ChatHelpers {
class Show;
} // namespace ChatHelpers

namespace Window {
class SessionController;
} // namespace Window

namespace HoursGram::LocalGifts {

struct ResolvedLocalGift {
	QString storageId;
	Data::StarGift gift;
};

[[nodiscard]] QString ExtractGiftSlug(const QString &input);

[[nodiscard]] bool HasLocalSlug(
	not_null<Main::Session*> session,
	const QString &slug);

[[nodiscard]] Data::StarGift MakeOwnedCopy(
	const Data::StarGift &source,
	not_null<PeerData*> ownerPeer);

[[nodiscard]] Data::SavedStarGift MakeSavedLocalGift(
	const Data::StarGift &gift,
	not_null<PeerData*> ownerPeer);

void ResolveSlug(
	not_null<Main::Session*> session,
	const QString &slug,
	Fn<void(std::optional<Data::StarGift>, QString error)> done);

void LoadLocalGiftsForPeer(
	not_null<PeerData*> peer,
	Fn<void(std::vector<ResolvedLocalGift>)> done);

void ShowLocalGiftBox(
	std::shared_ptr<ChatHelpers::Show> show,
	not_null<PeerData*> ownerPeer,
	const Data::StarGift &gift);

void ShowAddGiftByLinkBox(
	not_null<Window::SessionController*> controller,
	uint64 userId);

} // namespace HoursGram::LocalGifts
