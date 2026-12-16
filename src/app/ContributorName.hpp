#pragma once
#include "core/WorkloadRanking.hpp"
#include <algorithm>

namespace procglass {
// The returned view borrows the history or this scratch buffer until the next format.
struct ContributorName {
    static constexpr std::size_t capacity = 56;

    [[nodiscard]] std::string_view format(const WorkloadHistory& work, const HoverContributors& ranking,
                                          SubjectSlot root) {
        const auto member = ranking.busiestMember(root);
        // Windows client rankings identify a specific worker. Retain the job
        // context in its label without summing concurrent GPU engines.
        if (member == root && work.hasWindowsProcesses() && work.metadata(root).kind == SubjectKind::process)
            root = work.metadata(root).lane;
        const auto first = work.metadata(root).name();
        if (member == root || member == noSubject)
            return first;

        constexpr std::string_view arrow = " → ", gap = " → … → ", ellipsis = "…";
        // Build backwards and remember the longest suffix that leaves room for the root and a gap.
        auto begin = buffer_.end();
        auto suffix = begin;
        const auto prepend = [&](std::string_view text) {
            begin = std::copy_backward(text.begin(), text.end(), begin);
        };
        auto slot = member;
        while (slot != root && slot != noSubject) {
            const auto part = work.metadata(slot).name();
            if (first.size() + arrow.size() + part.size() > std::size_t(begin - buffer_.begin()))
                break;
            prepend(part);
            if (first.size() + gap.size() <= std::size_t(begin - buffer_.begin()))
                suffix = begin;
            prepend(arrow);
            slot = work.metadata(slot).parent;
        }
        if (slot == root) {
            prepend(first);
        } else if (suffix != buffer_.end()) {
            begin = suffix;
            prepend(gap);
            prepend(first);
        } else {
            // Keep both ends even if the executable names alone exceed the tooltip budget.
            begin = buffer_.end();
            const auto last = work.metadata(member).name();
            const auto separator = work.metadata(member).parent == root ? arrow : gap;
            const auto budget = capacity - separator.size();
            const auto rootBytes = std::min(first.size(), budget - std::min(last.size(), budget / 2));
            const auto clipped = [&](std::string_view text, std::size_t bytes) {
                if (text.size() > bytes) {
                    bytes -= ellipsis.size();
                    while (bytes && (static_cast<unsigned char>(text[bytes]) & 0xc0) == 0x80)
                        --bytes;
                    prepend(ellipsis);
                    text = text.substr(0, bytes);
                }
                prepend(text);
            };
            clipped(last, budget - rootBytes);
            prepend(separator);
            clipped(first, rootBytes);
        }
        return {begin, buffer_.end()};
    }

  private:
    std::array<char, capacity> buffer_;
};
} // namespace procglass
