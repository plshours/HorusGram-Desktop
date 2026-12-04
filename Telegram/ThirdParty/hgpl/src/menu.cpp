// C++20, hgpl/src/menu.cpp, menu registry.
#include "hgpl/menu.h"

#include <algorithm>

namespace hgpl {

std::string_view to_string(MenuType type) {
    switch (type) {
    case MenuType::MessageContext: return "message_context_menu";
    case MenuType::Drawer: return "drawer_menu";
    case MenuType::Main: return "main_menu";
    case MenuType::ChatAction: return "chat_action_menu";
    case MenuType::ProfileAction: return "profile_action_menu";
    }
    return "message_context_menu";
}

MenuType menu_type_from(std::string_view name) {
    if (name == "drawer_menu") return MenuType::Drawer;
    if (name == "main_menu") return MenuType::Main;
    if (name == "chat_action_menu") return MenuType::ChatAction;
    if (name == "profile_action_menu") return MenuType::ProfileAction;
    return MenuType::MessageContext;
}

void MenuTable::add(MenuItemRecord item) {
    if (item.plugin_id.empty() || item.item_id.empty()) return;
    for (auto& existing : items_) {
        if (existing.item_id == item.item_id) {
            existing = std::move(item);
            return;
        }
    }
    items_.push_back(std::move(item));
}

bool MenuTable::remove(std::string_view plugin_id, std::string_view item_id) {
    for (auto it = items_.begin(); it != items_.end(); ++it) {
        if (it->item_id == item_id) {
            if (it->plugin_id != plugin_id) return false;
            items_.erase(it);
            return true;
        }
    }
    return false;
}

void MenuTable::remove_plugin(std::string_view plugin_id) {
    items_.erase(
        std::remove_if(
            items_.begin(),
            items_.end(),
            [&](const MenuItemRecord& item) { return item.plugin_id == plugin_id; }),
        items_.end());
}

void MenuTable::clear() { items_.clear(); }

std::vector<MenuItemRecord> MenuTable::for_location(MenuType type) const {
    std::vector<MenuItemRecord> result;
    for (const auto& item : items_) {
        if (!item.alive) continue;
        if (item.menu_type == type || (type == MenuType::Main && item.menu_type == MenuType::Drawer)) {
            result.push_back(item);
        }
    }
    std::stable_sort(result.begin(), result.end(), [](const MenuItemRecord& a, const MenuItemRecord& b) {
        if (a.priority != b.priority) return a.priority > b.priority;
        return a.plugin_id < b.plugin_id;
    });
    return result;
}

const MenuItemRecord* MenuTable::find(std::string_view item_id) const {
    for (const auto& item : items_) {
        if (item.item_id == item_id) return &item;
    }
    return nullptr;
}

} // namespace hgpl
