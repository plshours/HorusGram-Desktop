/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "info/profile/info_profile_inner_widget.h"

#include "api/api_peer_photo.h"
#include "apiwrap.h"
#include "data/data_changes.h"
#include "data/data_channel.h"
#include "data/data_file_origin.h"
#include "data/data_forum_topic.h"
#include "data/data_peer.h"
#include "data/data_photo.h"
#include "data/data_saved_sublist.h"
#include "data/data_stories_ids.h"
#include "data/data_user.h"
#include "info/profile/tabs/adapters/info_profile_tab_chats.h"
#include "info/profile/tabs/adapters/info_profile_tab_media.h"
#include "info/profile/tabs/adapters/info_profile_tab_members.h"
#include "info/profile/tabs/adapters/info_profile_tab_peer_lists.h"
#include "info/profile/tabs/adapters/info_profile_tab_polls.h"
#include "info/profile/tabs/adapters/info_profile_tab_saved.h"
#include "info/profile/tabs/adapters/info_profile_tab_stories.h"
#include "info/profile/tabs/info_profile_tabs_host.h"
#include "info/profile/info_profile_actions.h"
#include "info/profile/info_profile_bot_media_previews.h"
#include "info/profile/info_profile_icon.h"
#include "info/profile/info_profile_members.h"
#include "info/profile/info_profile_shared_media_classic.h"
#include "info/profile/info_profile_top_bar.h"
#include "info/profile/info_profile_values.h"
#include "info/profile/info_profile_widget.h"
#include "info/saved/info_saved_music_widget.h"
#include "info/info_controller.h"
#include "info/info_memento.h"
#include "info/info_wrap_widget.h"
#include "info_profile_actions.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "ui/text/custom_emoji_helper.h"
#include "ui/text/format_song_document_name.h"
#include "ui/text/text_utilities.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/scroll_area.h"
#include "ui/widgets/shadow.h"
#include "ui/wrap/fade_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "ui/wrap/padding_wrap.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "ui/new_badges.h"
#include "ui/painter.h"
#include "ui/ui_utility.h"
#include "ui/vertical_list.h"

#include "hoursgram/customization/profile_music_balance.h"
#include "styles/style_hoursgram_design.h"
#include "styles/style_info.h"

// HorusGram includes
#include "ayu/ayu_settings.h"


namespace Info {
namespace Profile {

namespace {

constexpr auto kMembersInlineMax = 5;

[[nodiscard]] rpl::producer<bool> MembersInTabValue(not_null<PeerData*> peer) {
	const auto channel = peer->asChannel();
	return MembersCountValue(
		peer
	) | rpl::filter([=](int count) {
		return (count > 0) && (!channel || channel->membersCountKnown());
	}) | rpl::map([](int count) {
		return (count > kMembersInlineMax);
	}) | rpl::take(1);
}

void AddUnofficialSecurityRiskWarning(
		not_null<Ui::VerticalLayout*> layout,
		not_null<UserData*> user) {
	const auto wrap = layout->add(
		object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
			layout,
			object_ptr<Ui::VerticalLayout>(layout)));
	const auto content = wrap->entity();
	user->session().changes().peerFlagsValue(
		user,
		Data::PeerUpdate::Flag::FullInfo
	) | rpl::on_next([=] {
		while (content->count()) {
			delete content->widgetAt(0);
		}
		if (user->unofficialSecurityRisk()) {
			auto helper = Ui::Text::CustomEmojiHelper();
			auto icon = helper.paletteDependent(Ui::AttentionMarkEmoji());
			auto label = object_ptr<Ui::FlatLabel>(
				content,
				tr::lng_profile_unofficial_warning(
					lt_icon,
					rpl::single(std::move(icon)),
					lt_name,
					rpl::single(TextWithEntities{ user->firstName }),
					tr::marked),
				st::defaultDividerLabel.label,
				st::defaultPopupMenu,
				helper.context([=] { content->update(); }));
			content->add(object_ptr<Ui::DividerLabel>(
				content,
				std::move(label),
				st::defaultBoxDividerLabelPadding,
				st::defaultDividerLabel.bar,
				RectParts()));
		}
		content->resizeToWidth(content->width());
	}, content->lifetime());
	using namespace rpl::mappers;
	wrap->toggleOn(
		content->heightValue() | rpl::map(_1 > 0),
		anim::type::instant);
}

// HoursGram: the media tabs of a profile are tiles with an icon, and the
// caption says how much is inside: "6 gifts", "1 photo", "1 video".
void Decorate(MediaTabDescriptor &tab, const style::icon &icon) {
	tab.icon = &icon;
}

void Decorate(
		MediaTabDescriptor &tab,
		const style::icon &icon,
		rpl::producer<int> count,
		Fn<QString(int)> caption) {
	tab.icon = &icon;
	tab.title = rpl::combine(
		std::move(tab.title),
		std::move(count)
	) | rpl::map([=](TextWithEntities title, int value) {
		return (value > 0)
			? Ui::Text::WithEntities(caption(value))
			: title;
	});
}

[[nodiscard]] const style::icon &MediaTabIcon(Storage::SharedMediaType type) {
	using Type = Storage::SharedMediaType;
	switch (type) {
	case Type::Video: return st::infoIconMediaVideo;
	case Type::File: return st::infoIconMediaFile;
	case Type::Link: return st::infoIconMediaLink;
	case Type::MusicFile: return st::infoIconMediaAudio;
	case Type::RoundVoiceFile: return st::infoIconMediaVoice;
	case Type::GIF: return st::infoIconMediaGif;
	case Type::Poll: return st::infoTabIconPoll;
	default: break;
	}
	return st::infoIconMediaPhoto;
}

[[nodiscard]] Fn<QString(int)> MediaTabCaption(
		Storage::SharedMediaType type) {
	using Type = Storage::SharedMediaType;
	switch (type) {
	case Type::Photo: return [](int count) {
		return tr::lng_profile_photos(tr::now, lt_count, count);
	};
	case Type::Video: return [](int count) {
		return tr::lng_profile_videos(tr::now, lt_count, count);
	};
	case Type::File: return [](int count) {
		return tr::lng_profile_files(tr::now, lt_count, count);
	};
	case Type::Link: return [](int count) {
		return tr::lng_profile_shared_links(tr::now, lt_count, count);
	};
	case Type::MusicFile: return [](int count) {
		return tr::lng_profile_songs(tr::now, lt_count, count);
	};
	case Type::RoundVoiceFile: return [](int count) {
		return tr::lng_profile_audios(tr::now, lt_count, count);
	};
	case Type::GIF: return [](int count) {
		return tr::lng_profile_gifs(tr::now, lt_count, count);
	};
	case Type::Poll: return [](int count) {
		return tr::lng_profile_polls(tr::now, lt_count, count);
	};
	default: break;
	}
	return [](int count) { return QString::number(count); };
}

} // namespace

InnerWidget::InnerWidget(
	QWidget *parent,
	not_null<Controller*> controller,
	Origin origin)
: RpWidget(parent)
, _controller(controller)
, _peer(_controller->key().peer())
, _migrated(_controller->migrated())
, _topic(_controller->key().topic())
, _sublist(_controller->key().sublist())
, _savedMessages(_controller->key().savedMessages() != nullptr)
, _content(setupContent(this, origin)) {
	_content->heightValue(
	) | rpl::on_next([this](int height) {
		if (!_inResize) {
			resizeToWidth(width());
			updateDesiredHeight();
		}
	}, lifetime());
}

rpl::producer<> InnerWidget::backRequest() const {
	return _backClicks.events();
}

object_ptr<Ui::RpWidget> InnerWidget::setupContent(
		not_null<RpWidget*> parent,
		Origin origin) {
	if (const auto user = _peer->asUser()) {
		user->session().changes().peerFlagsValue(
			user,
			Data::PeerUpdate::Flag::FullInfo
		) | rpl::on_next([=] {
			const auto &photos = user->session().api().peerPhoto();
			if (const auto original = photos.nonPersonalPhoto(user)) {
				// Preload it for the edit contact box.
				_nonPersonalView = original->createMediaView();
				const auto id = peerToUser(user->id);
				original->load(Data::FileOriginFullUser{ id });
			}
		}, lifetime());
	}

	auto result = object_ptr<Ui::VerticalLayout>(parent);

	if (!_savedMessages && !_topic) {
		HoursGram::Customization::AddProfileMusicBalance(
			result.data(),
			_controller,
			_sublist ? _sublist->sublistPeer().get() : _peer.get());
	}
	if (!_savedMessages) {
		if (const auto user = _peer->asUser()) {
			AddUnofficialSecurityRiskWarning(result.data(), user);
		}
	}

	const auto skip = st::infoProfileSkip;
	Ui::AddSkip(result.data(), skip);
	auto blocks = Ui::VerticalBlocks(result.data(), {
		.skip = skip,
		.duration = st::infoSlideDuration,
		.cards = ProfileCards(),
	});
	if (_topic && _topic->creating()) {
		Ui::AddSkip(result.data(), skip);
		return result;
	}

	if (!_savedMessages) {
		AddDetailsBlocks(
			blocks,
			_controller,
			_peer,
			_topic,
			_sublist,
			origin);
	}

	const auto bot = (_topic || _sublist) ? nullptr : _peer->asBot();
	const auto tabs = UseProfileMediaTabs();
	auto sharedTracker = Ui::MultiSlideTracker();
	if (!tabs) {
		auto sharedMediaWidget = SetupSharedMediaClassic(
			result.data(),
			_controller,
			_peer,
			_topic,
			_sublist,
			_migrated,
			sharedTracker);
		const auto raw = sharedMediaWidget.data();
		_sharedMediaWrap = raw;
		blocks.addSeparator();
		blocks.add(std::move(sharedMediaWidget));
	}

	const auto appendSharedTabs = [&](auto &tabs) {
		using namespace rpl::mappers;
		const auto tabsPeer = _sublist ? _sublist->sublistPeer() : _peer;
		const auto topicRootId = _topic ? _topic->rootId() : MsgId();
		const auto monoforumPeerId = _sublist
			? _sublist->sublistPeer()->id
			: PeerId();
		const auto countValue = [&](Storage::SharedMediaType type) {
			return SharedMediaCountValue(
				_peer,
				topicRootId,
				monoforumPeerId,
				_migrated,
				type);
		};
		const auto addTab = [&](Storage::SharedMediaType type) {
			tabs.push_back(MakeMediaTabDescriptor(
				type,
				countValue(type) | rpl::map(_1 > 0)));
			Decorate(
				tabs.back(),
				MediaTabIcon(type),
				countValue(type),
				MediaTabCaption(type));
		};
		const auto addMediaTabs = [&] {
			using Type = Storage::SharedMediaType;
			tabs.push_back(MakeMediaTabDescriptor(
				Type::PhotoVideo,
				rpl::combine(
					MediaTabsExpandedValue(),
					countValue(Type::Photo),
					countValue(Type::Video)
				) | rpl::map([](bool expanded, int photos, int videos) {
					return !expanded && (photos + videos > 0);
				})));
			Decorate(tabs.back(), st::infoIconMediaPhoto);
			const auto addSplit = [&](Type type) {
				tabs.push_back(MakeMediaTabDescriptor(
					type,
					rpl::combine(
						MediaTabsExpandedValue(),
						countValue(type)
					) | rpl::map([](bool expanded, int count) {
						return expanded && (count > 0);
					})));
				Decorate(
					tabs.back(),
					MediaTabIcon(type),
					countValue(type),
					MediaTabCaption(type));
			};
			addSplit(Type::Photo);
			addSplit(Type::Video);
		};
		if (_savedMessages) {
			tabs.push_back(MakeChatsTabDescriptor());
			Decorate(tabs.back(), st::hoursgramIconChats);
		}
		if (!_topic && !_savedMessages) {
			tabs.push_back(MakeStoriesTabDescriptor(tabsPeer));
			const auto isChannel = tabsPeer->isChannel();
			auto storiesCount = rpl::single(0) | rpl::then(
				Data::AlbumStoriesIds(
					tabsPeer,
					0, // Data::kStoriesAlbumIdSaved
					ServerMaxStoryId - 1,
					0
				) | rpl::map([](const Data::StoriesIdsSlice &slice) {
					return slice.fullCount().value_or(0);
				}));
			Decorate(
				tabs.back(),
				st::infoIconMediaStories,
				std::move(storiesCount),
				[isChannel](int count) {
					return isChannel
						? tr::lng_profile_posts(tr::now, lt_count, count)
						: tr::lng_profile_saved_stories(
							tr::now,
							lt_count,
							count);
				});
		}
		if (!_topic && !_savedMessages && !_sublist) {
			tabs.push_back(MakeGiftsTabDescriptor(_peer));
			Decorate(
				tabs.back(),
				st::infoTabIconGifts,
				PeerGiftsCountValue(_peer),
				[](int count) {
					return tr::lng_profile_peer_gifts(
						tr::now,
						lt_count,
						count);
				});
		}
		if ((_peer->isChat() || _peer->isMegagroup())
			&& !_peer->isMonoforum()
			&& !_topic
			&& !_sublist) {
			tabs.push_back(MakeMembersTabDescriptor(
				_peer,
				MembersInTabValue(_peer)));
			Decorate(
				tabs.back(),
				st::infoIconMediaGroup,
				MembersCountValue(_peer),
				[](int count) {
					return tr::lng_chat_status_members(
						tr::now,
						lt_count_decimal,
						count);
				});
		}
		addMediaTabs();
		if (!_topic && !_savedMessages) {
			tabs.push_back(MakeSavedTabDescriptor(tabsPeer));
			Decorate(
				tabs.back(),
				st::infoIconMediaSaved,
				SavedSublistCountValue(tabsPeer),
				[](int count) {
					return tr::lng_profile_saved_messages(
						tr::now,
						lt_count,
						count);
				});
		}
		addTab(Storage::SharedMediaType::File);
		addTab(Storage::SharedMediaType::Link);
		addTab(Storage::SharedMediaType::MusicFile);
		tabs.push_back(MakePollsTabDescriptor(
			countValue(Storage::SharedMediaType::Poll) | rpl::map(_1 > 0)));
		Decorate(
			tabs.back(),
			MediaTabIcon(Storage::SharedMediaType::Poll),
			countValue(Storage::SharedMediaType::Poll),
			MediaTabCaption(Storage::SharedMediaType::Poll));
		addTab(Storage::SharedMediaType::RoundVoiceFile);
		addTab(Storage::SharedMediaType::GIF);
		if (!_topic && !_sublist && !_savedMessages) {
			if (const auto user = _peer->asUser()) {
				tabs.push_back(MakeCommonGroupsTabDescriptor(user));
				Decorate(
					tabs.back(),
					st::infoIconMediaGroup,
					CommonGroupsCountValue(user),
					[](int count) {
						return tr::lng_profile_common_groups(
							tr::now,
							lt_count,
							count);
					});
			}
			if ((_peer->asBot() || _peer->asBroadcast())
				&& !AyuSettings::getInstance().hideSimilarChannels()) {
				tabs.push_back(MakeSimilarPeersTabDescriptor(_peer));
				const auto isBroadcast = _peer->isBroadcast();
				Decorate(
					tabs.back(),
					isBroadcast ? st::infoTabIconChannel : st::infoTabIconBot,
					SimilarPeersCountValue(_peer),
					[isBroadcast](int count) {
						return isBroadcast
							? tr::lng_profile_similar_channels(
								tr::now,
								lt_count,
								count)
							: tr::lng_profile_similar_bots(
								tr::now,
								lt_count,
								count);
					});
			}
		}
	};
	const auto addTabsHost = [&] {
		auto descriptors = std::vector<MediaTabDescriptor>();
		if (bot) {
			descriptors.push_back(MakeBotMediaPreviewsTab(bot));
			Decorate(descriptors.back(), st::infoTabIconBot);
		}
		if (tabs) {
			appendSharedTabs(descriptors);
		}
		auto tabsHost = object_ptr<TabsHost>(
			result.data(),
			TabsHost::Descriptor{
				.context = MediaTabContext{
					.controller = _controller,
					.peer = _peer,
					.topic = _topic,
					.sublist = _sublist,
					.migrated = _migrated,
					.onlineCountChanged = [this](int count) {
						_onlineCount.fire_copy(count);
					},
				},
				.tabs = std::move(descriptors),
			});
		const auto raw = tabsHost.data();
		_tabsHost = raw;
		raw->scrollToRequests(
		) | rpl::on_next([this, raw](Ui::ScrollToRequest request) {
			const auto shift = MapFrom(this, raw, QPoint()).y();
			_scrollToRequests.fire({
				request.ymin + shift,
				(request.ymax < 0) ? -1 : (request.ymax + shift),
			});
		}, raw->lifetime());
		blocks.addSeparator();
		blocks.add(std::move(tabsHost));
	};
	if (_topic || _sublist || _savedMessages) {
		if (tabs) {
			addTabsHost();
			if (_savedMessages) {
				// The bar is pinned at its minimum height there, so the
				// tabs behave as docked from the very start.
				_tabsDocked = true;
			}
		}
		Ui::AddSkip(result.data(), skip);
		return result;
	}
	blocks.addSeparator();
	blocks.add(SetupChannelMembersAndManage(
		_controller,
		result.data(),
		_peer));
	blocks.addSeparator();
	AddActionsBlocks(blocks, _controller, _peer);
	if ((_peer->isChat() || _peer->isMegagroup())
		&& !_peer->isMonoforum()) {
		auto shown = [&]() -> rpl::producer<bool> {
			if (!tabs) {
				return rpl::single(true);
			}
			return MembersInTabValue(_peer) | rpl::map([](bool inTab) {
				return !inTab;
			});
		}();
		blocks.addSeparator();
		blocks.add(makeMembersPart(result.data(), std::move(shown)));
	}
	if (tabs || bot) {
		addTabsHost();
	}
	Ui::AddSkip(result.data(), skip);
	return result;
}

Ui::VerticalBlocks::Part InnerWidget::makeMembersPart(
		not_null<QWidget*> parent,
		rpl::producer<bool> shown) {
	auto wrap = object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
		parent,
		object_ptr<Ui::VerticalLayout>(parent));
	const auto raw = wrap.data();
	const auto inner = raw->entity();
	const auto toggled = raw->lifetime().make_state<rpl::variable<bool>>();
	raw->toggleOn(toggled->value(), anim::type::instant);

	using namespace rpl::mappers;
	std::move(
		shown
	) | rpl::filter(_1) | rpl::take(1) | rpl::on_next([=] {
		_members = inner->add(object_ptr<Members>(inner, _controller));
		_members->scrollToRequests(
		) | rpl::on_next([this](Ui::ScrollToRequest request) {
			auto min = (request.ymin < 0)
				? request.ymin
				: MapFrom(this, _members, QPoint(0, request.ymin)).y();
			auto max = (request.ymin < 0)
				? MapFrom(this, _members, QPoint()).y()
				: (request.ymax < 0)
				? request.ymax
				: MapFrom(this, _members, QPoint(0, request.ymax)).y();
			_scrollToRequests.fire({ min, max });
		}, _members->lifetime());
		_members->onlineCountValue(
		) | rpl::on_next([=](int count) {
			_onlineCount.fire_copy(count);
		}, _members->lifetime());
		_members->fullCountValue(
		) | rpl::on_next([=](int count) {
			*toggled = (count > 0);
		}, _members->lifetime());
	}, raw->lifetime());
	return {
		.widget = std::move(wrap),
		.shown = raw->toggledValue(),
	};
}

int InnerWidget::countDesiredHeight() const {
	return _content->height() + (_members
		? (_members->desiredHeight() - _members->height())
		: 0);
}

void InnerWidget::visibleTopBottomUpdated(
		int visibleTop,
		int visibleBottom) {
	setChildVisibleTopBottom(_content, visibleTop, visibleBottom);
	if (_tabsHost) {
		const auto top = MapFrom(this, _tabsHost, QPoint()).y();
		if (!_clampingTabsScroll && (top > 0) && _tabsHost->searching()) {
			const auto offDock = _tabsHost->searchContentFits()
				? (visibleTop != top)
				: (visibleTop < top);
			if (offDock) {
				_clampingTabsScroll = true;
				_scrollToRequests.fire({ top, -1 });
				_clampingTabsScroll = false;
				return;
			}
		}
		_tabsHost->setVisibleRegion(visibleTop - top, visibleBottom - top);
		_tabsDocked = _savedMessages
			|| ((top > 0) && (visibleTop >= top));
	}
}

void InnerWidget::saveState(not_null<Memento*> memento) {
	if (_members) {
		memento->setMembersState(_members->saveState());
	}
	if (_tabsHost) {
		memento->setTabsState(_tabsHost->saveState());
	}
}

void InnerWidget::restoreState(not_null<Memento*> memento) {
	if (_members) {
		_members->restoreState(memento->membersState());
	}
	if (_sharedMediaWrap) {
		_sharedMediaWrap->finishAnimating();
	}
	if (_tabsHost) {
		_tabsHost->restoreState(memento->tabsState());
	}
}

rpl::producer<Ui::ScrollToRequest> InnerWidget::scrollToRequests() const {
	return _scrollToRequests.events();
}

rpl::producer<int> InnerWidget::desiredHeightValue() const {
	return _desiredHeight.value();
}

int InnerWidget::resizeGetHeight(int newWidth) {
	_inResize = true;
	auto guard = gsl::finally([&] { _inResize = false; });

	_content->resizeToWidth(newWidth);
	_content->moveToLeft(0, 0);
	updateDesiredHeight();
	return _content->heightNoMargins();
}

void InnerWidget::enableBackButton() {
	_backToggles.force_assign(true);
}

void InnerWidget::showFinished() {
	_showFinished.fire({});
}

void InnerWidget::checkBeforeCloseByEscape(Fn<void()> close) {
	if (const auto top = _topBar.get()) {
		top->checkBeforeCloseByEscape(std::move(close));
	} else {
		close();
	}
}

bool InnerWidget::searchAvailable() const {
	const auto top = _topBar.get();
	return top && top->searchAvailable();
}

void InnerWidget::showSearch() {
	if (const auto top = _topBar.get()) {
		top->showSearch();
	}
}

bool InnerWidget::hasFlexibleTopBar() const {
	return true;
}

base::weak_qptr<Ui::RpWidget> InnerWidget::createPinnedToTop(
		not_null<Ui::RpWidget*> parent) {
	const auto shown = _sublist ? _sublist->sublistPeer().get() : _peer.get();
	const auto content = Ui::CreateChild<TopBar>(
		parent,
		TopBar::Descriptor{
			.controller = _controller->parentController(),
			.key = _controller->key(),
			.wrap = _controller->wrapValue(),
			.peer = _sublist ? shown : nullptr,
			.backToggles = _backToggles.value(),
			.showFinished = _showFinished.events(),
			.customStatus = (_savedMessages
				? SavedChatsCountStatus(&_peer->session())
				: rpl::producer<TextWithEntities>()),
			.showSavedMusic = [controller = _controller, shown] {
				controller->showSection(Info::Saved::MakeMusic(shown));
			},
		});
	content->backRequest(
	) | rpl::start_to_stream(_backClicks, content->lifetime());
	content->setOnlineCount(_onlineCount.events());
	if (_tabsHost) {
		content->bindActiveTab(
			_tabsHost->activeTabBindings(),
			_tabsDocked.value());
	} else if (_members
		&& UseProfileMediaTabs()
		&& (_controller->wrap() == Wrap::Side)) {
		const auto members = _members;
		content->setupStandaloneGroupControl(
			members->groupByRoleValue(),
			members->groupByRoleAvailableValue(),
			members->rowsVisibleValue(),
			crl::guard(members, [=](bool grouped) {
				members->setGroupByRole(grouped);
			}));
	}
	_topBar = content;
	return base::make_weak(not_null<Ui::RpWidget*>{ content });
}

base::weak_qptr<Ui::RpWidget> InnerWidget::createPinnedToBottom(
		not_null<Ui::RpWidget*> parent) {
	return nullptr;
}

} // namespace Profile
} // namespace Info
