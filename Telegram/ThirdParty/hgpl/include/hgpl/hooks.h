// C++20 header, hgpl, hook registry and hook result contract (exteraGram semantics).
#pragma once

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

#include "hgpl/json.h"

namespace hgpl {

enum class HookStrategy { Default, Cancel, Modify, ModifyFinal };

std::string_view to_string(HookStrategy strategy);
HookStrategy hook_strategy_from(std::string_view name);

struct HookResult {
    HookStrategy strategy = HookStrategy::Default;
    Json payload; // parameters/request/response/update/updates depending on the hook kind

    bool cancelled() const { return strategy == HookStrategy::Cancel; }
    bool replaces() const {
        return strategy == HookStrategy::Modify || strategy == HookStrategy::ModifyFinal;
    }
};

enum class HookKind { PreRequest, PostRequest, Update, Updates, SendMessage };

std::string_view to_string(HookKind kind);

struct HookSubscription {
    std::string plugin_id;
    HookKind kind = HookKind::PreRequest;
    std::string event; // "TL_messages_setTyping", empty for SendMessage
    bool match_substring = false;
    int priority = 0;
};

// Ordered registry: higher priority first, then plugin id for a stable order.
class HookTable {
public:
    void add(HookSubscription subscription);
    void remove_plugin(std::string_view plugin_id);
    void remove(std::string_view plugin_id, HookKind kind, std::string_view event);
    void clear();

    // Subscriptions that would fire for this event, in dispatch order.
    std::vector<HookSubscription> interested(HookKind kind, std::string_view event) const;

    bool has_plugin(std::string_view plugin_id) const;
    size_t size() const { return subscriptions_.size(); }

private:
    std::vector<HookSubscription> subscriptions_;
};

} // namespace hgpl
