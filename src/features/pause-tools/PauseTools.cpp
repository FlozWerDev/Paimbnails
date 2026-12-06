#include "PauseTools.hpp"

#include <algorithm>

namespace paimon::pause_tools {
namespace {
// function-local so $execute registrations in other files never see it unconstructed.
std::vector<Tool>& registry() {
    static std::vector<Tool> tools;
    return tools;
}
} // namespace

void add(Tool tool) {
    registry().push_back(std::move(tool));
}

std::vector<Tool const*> availableTools() {
    std::vector<Tool const*> out;
    for (auto const& tool : registry()) {
        if (!tool.open || !tool.makeIcon) continue;
        if (tool.available && !tool.available()) continue;
        out.push_back(&tool);
    }
    std::stable_sort(out.begin(), out.end(), [](Tool const* a, Tool const* b) { return a->order < b->order; });
    return out;
}

} // namespace paimon::pause_tools
