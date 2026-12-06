#pragma once

#include "PaiAst.hpp"
#include <vector>

namespace paimon::mods {

// Built-in starter .pmod templates so users can test hot-loading immediately
// or remix them inside PaiForge.
std::vector<PmodDocument> getStarterModTemplates();
PmodDocument makeEmptyModTemplate(std::string const& name, std::string const& author, int accountId);

} // namespace paimon::mods
