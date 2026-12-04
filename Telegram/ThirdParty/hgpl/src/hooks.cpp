// C++20, hgpl/src/hooks.cpp, hook registry ordering and matching.
#include "hgpl/hooks.h"

namespace hgpl {

std::string_view to_string(HookStrategy strategy) {
    switch (strategy) {
    case HookStrategy::Default: return "DEFAULT";
    case HookStrategy::Cancel: return "CANCEL";
    case HookStrategy::Modify: return "MODIFY";
    case HookStrategy::ModifyFinal: return "MODIFY_FINAL";
    }
    return "DEFAULT";
}

HookStrategy hook_strategy_from(std::string_view name) {
    if (name == "CANCEL") return HookStrategy::Cancel;
    if (name == "MODIFY") return HookStrategy::Modify;
    if (name == "MODIFY_FINAL") return HookStrategy::ModifyFinal;
    return HookStrategy::Default;
}

std::string_view to_string(HookKind kind) {
    switch (kind) {
    case HookKind::PreRequest: return "pre_request";
    case HookKind::PostRequest: return "post_request";
    case HookKind::Update: return "update";
    case HookKind::Updates: return "updates";
    case HookKind::SendMessage: return "send_message";
    }
    return "pre_request";
}

void HookTable::add(HookSubscription subscription) {
    if (subscription.plugin_id.empty()) return;
    // Re-registering the same (plugin, kind, event) replaces the old entry, like the
    // Android controller which keys hooks by plugin and event.
    for (auto& existing : subscriptions_) {
        if (existing.plugin_id == subscription.plugin_id && existing.kind == subscription.kind
            && existing.event == subscription.event) {
            existing = std::move(subscription);
            return;
        }
    }
    subscriptions_.push_back(std::move(subscription));
}

void HookTable::remove_plugin(std::string_view plugin_id) {
    subscriptions_.erase(
        std::remove_if(
            subscriptions_.begin(),
            subscriptions_.end(),
            [&](const HookSubscription& item) { return item.plugin_id == plugin_id; }),
        subscriptions_.end());
}

void HookTable::remove(std::string_view plugin_id, HookKind kind, std::string_view event) {
    subscriptions_.erase(
        std::remove_if(
            subscriptions_.begin(),
            subscriptions_.end(),
            [&](const HookSubscription& item) {
                return item.plugin_id == plugin_id && item.kind == kind && item.event == event;
            }),
        subscriptions_.end());
}

void HookTable::clear() { subscriptions_.clear(); }

std::vector<HookSubscription> HookTable::interested(HookKind kind, std::string_view event) const {
    std::vector<HookSubscription> matches;
    for (const auto& item : subscriptions_) {
        if (item.kind != kind) continue;
        if (kind == HookKind::SendMessage) {
            matches.push_back(item);
            continue;
        }
        if (item.match_substring) {
            if (!event.empty() && event.find(item.event) != std::string_view::npos) {
                matches.push_back(item);
            }
        } else if (item.event == event) {
            matches.push_back(item);
        }
    }
    std::stable_sort(matches.begin(), matches.end(), [](const HookSubscription& a, const HookSubscription& b) {
        if (a.priority != b.priority) return a.priority > b.priority;
        return a.plugin_id < b.plugin_id;
    });
    return matches;
}

bool HookTable::has_plugin(std::string_view plugin_id) const {
    return std::any_of(
        subscriptions_.begin(),
        subscriptions_.end(),
        [&](const HookSubscription& item) { return item.plugin_id == plugin_id; });
}

} // namespace hgpl
