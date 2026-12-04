#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>

namespace aegis {

nlohmann::json trimConversationTurns(const nlohmann::json &messages,
                                    std::size_t retainedTurns,
                                    std::size_t &droppedTurns);

} // namespace aegis
