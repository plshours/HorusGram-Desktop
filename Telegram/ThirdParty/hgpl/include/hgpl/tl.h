// C++20 header, hgpl, TL constructor naming used by the hook surface.
#pragma once

#include <cstdint>
#include <string_view>

#include "hgpl/json.h"

namespace hgpl::tl {

// "TL_updateNewMessage" for 0x1f2b0afd, empty view for an unknown id.
[[nodiscard]] std::string_view constructor_name(std::uint32_t id) noexcept;

// {"_": "TL_..."} or {"_": "", "id": <id>} when the table has no entry.
[[nodiscard]] Json named_object(std::uint32_t id);

} // namespace hgpl::tl
