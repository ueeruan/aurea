#pragma once

#include <string>
#include <string_view>

namespace aurea::effect_categories {

inline constexpr char kFileName[] = "custom-effect-categories.json";

/// App-local organizer. Commands edit shortcuts, never a project or the catalog.
/// Each call returns the committed categories in display order, even on a rejected edit.
[[nodiscard]] std::string handle(const std::string& documentsDirectory, std::string_view request);

} // namespace aurea::effect_categories
