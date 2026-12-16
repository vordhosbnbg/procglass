// Build the anonymous regression program without driver access. The build
// checks the complete output against the independently pinned Python export.
#include "collect/windows/NvidiaDirectAssembler.hpp"

namespace procglass::windows::detail::direct::topology {
#include "WindowsCounterLayout.inc"
}

using namespace procglass::windows::detail::direct;
namespace {
struct Reference {
    static constexpr Word groups = topology::maxGpcs;
    using Output = Profile;
    static constexpr auto& fixed = assembly::seed::fixed;
    static constexpr auto& sm = assembly::seed::sm;
    static bool accepts(const topology::Layout&, const Profile& profile) {
        return profile.wellFormed() && profile.plan.used == 4084 && profile.plan.count == 60;
    }
};
} // namespace

int main() {
    Profile profile;
    if (!topology::valid(topology::expectedLayout) ||
        !assembly::Assembler<Reference>(topology::expectedLayout).generate(profile))
        return 1;
    // Keep the canonical spelling used by windowsPmProgram.encode.
    std::puts("constexpr char expectedGpu[] = \"\";\nconstexpr Setting settings[] = {");
    for (auto row : std::span(profile.operations).first(profile.plan.used))
        std::printf("{0x%x,0x%x,0x%x},\n", row.offset, row.value, row.mask);
    std::puts("};\nconstexpr Batch batches[] = {");
    for (auto batch : std::span(profile.plan.requests).first(profile.plan.count))
        std::printf("{%u,%u},\n", batch.first, batch.count);
    std::puts("};");
    return std::fflush(stdout) || std::ferror(stdout);
}
