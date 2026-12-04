#pragma once

#include <string>

namespace aegis {

void writeFileAtomically(const std::string &path, const std::string &contents);

} // namespace aegis
