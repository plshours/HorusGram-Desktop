// C++20, hgpl/src/tl.cpp, constructor-id lookup over the generated schema table.
#include "hgpl/tl.h"

#include "hgpl/tl_names.generated.h"

namespace hgpl::tl {
namespace {

[[nodiscard]] bool before(std::uint32_t id, const NameEntry &entry) noexcept {
	return id < entry.id;
}

} // namespace

std::string_view constructor_name(std::uint32_t id) noexcept {
	std::size_t low = 0;
	std::size_t high = kConstructorCount;
	while (low < high) {
		const auto middle = low + (high - low) / 2;
		const auto &entry = kConstructorNames[middle];
		if (entry.id == id) {
			return entry.name;
		} else if (before(id, entry)) {
			high = middle;
		} else {
			low = middle + 1;
		}
	}
	return {};
}

Json named_object(std::uint32_t id) {
	auto object = Json::Object{};
	const auto name = constructor_name(id);
	if (!name.empty()) {
		object["_"] = std::string(name);
	} else {
		object["_"] = std::string();
		object["id"] = Json(static_cast<double>(id));
	}
	return Json(std::move(object));
}

} // namespace hgpl::tl
