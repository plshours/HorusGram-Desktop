// C++20 header, hgpl, menu registry mirroring exteraGram menu types.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "hgpl/json.h"

namespace hgpl {

enum class MenuType {
    MessageContext,
    Drawer,
    Main,
    ChatAction,
    ProfileAction,
};

std::string_view to_string(MenuType type);
MenuType menu_type_from(std::string_view name);

struct MenuItemRecord {
    std::string plugin_id;
    std::string item_id;
    MenuType menu_type = MenuType::MessageContext;
    std::string text;
    std::string subtext;
    std::string icon;
    std::string condition; // MVEL in exteraGram; evaluated by the host UI layer
    int priority = 0;
    int click_callback = -1; // engine-side function id
    bool alive = true;
};

class MenuTable {
public:
    void add(MenuItemRecord item);
    bool remove(std::string_view plugin_id, std::string_view item_id);
    void remove_plugin(std::string_view plugin_id);
    void clear();

    // Drawer items also surface in the main menu, matching the Android controller.
    std::vector<MenuItemRecord> for_location(MenuType type) const;
    const MenuItemRecord* find(std::string_view item_id) const;

    size_t size() const { return items_.size(); }

private:
    std::vector<MenuItemRecord> items_;
};

} // namespace hgpl
