#include "conversation_history.h"

#include <vector>

namespace aegis {
namespace {

bool isUserMessage(const nlohmann::json &message) {
  return message.is_object() && message.contains("role") &&
         message.at("role").is_string() &&
         message.at("role").get<std::string>() == "user";
}

} // namespace

nlohmann::json trimConversationTurns(const nlohmann::json &messages,
                                    std::size_t retainedTurns,
                                    std::size_t &droppedTurns) {
  droppedTurns = 0;
  if (!messages.is_array() || messages.empty())
    return messages;

  const bool hasSystem = messages.front().is_object() &&
                         messages.front().value("role", "") == "system";
  const std::size_t firstTurn = hasSystem ? 1 : 0;
  std::vector<nlohmann::json> turns;
  for (std::size_t i = firstTurn; i < messages.size(); ++i) {
    const auto &message = messages.at(i);
    if (turns.empty() || isUserMessage(message))
      turns.push_back(nlohmann::json::array());
    turns.back().push_back(message);
  }

  while (turns.size() > retainedTurns) {
    turns.erase(turns.begin());
    ++droppedTurns;
  }

  nlohmann::json result = nlohmann::json::array();
  if (hasSystem)
    result.push_back(messages.front());
  for (const auto &turn : turns)
    for (const auto &message : turn)
      result.push_back(message);
  return result;
}

} // namespace aegis
