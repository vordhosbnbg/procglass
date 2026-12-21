// Build the anonymous regression program without driver access. The build
// checks the complete output against the independently pinned Python export.
#include "collect/nvidia/Assembler.hpp"
#include <cstdio>

namespace procglass::nvidia::topology {
#include "WindowsCounterLayout.inc"
}

using namespace procglass::nvidia;
int main() {
    Profile profile;
    if (!topology::valid(topology::expectedLayout) ||
        !assembly::Assembler<assembly::Ampere>(topology::expectedLayout).generate(profile) ||
        profile.plan.used != 4084 || profile.plan.count != 60)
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
