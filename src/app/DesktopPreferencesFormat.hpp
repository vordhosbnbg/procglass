#pragma once
#include "app/DesktopPreferences.hpp"

namespace procglass::detail {
inline constexpr std::size_t deviceIdLimit = 8192;
inline void appendGraphSpec(std::vector<GraphSpec>& target, std::string_view text) {
    const auto sep = text.find('=');
    const auto label = text.substr(0, sep);
    const auto id = sep == text.npos ? std::string_view{} : text.substr(sep + 1);
    if (id.size() > deviceIdLimit || id.find('\0') != id.npos)
        return;
    for (auto resource : defaultGraphOrder) {
        if (label != resourceLabel(resource) ||
            (!id.empty() && (resource == Resource::cpu || resource == Resource::memory)))
            continue;
        if (std::ranges::none_of(target,
                                 [&](const GraphSpec& spec) { return spec.resource == resource && spec.device == id; }))
            target.push_back({resource, std::string(id)});
        break;
    }
}
} // namespace procglass::detail
