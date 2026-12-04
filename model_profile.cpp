#include "model_profile.h"

#include <cmath>
#include <stdexcept>

namespace aegis {

void ModelProfile::validate() const {
  if (!std::isfinite(temperature) || temperature < 0.0 || temperature > 2.0)
    throw std::invalid_argument("Temperature must be between 0 and 2.");
  if (maxTokens < 32 || maxTokens > 8192)
    throw std::invalid_argument("Maximum tokens must be between 32 and 8192.");
  if (contextSize < 512 || contextSize > 131072)
    throw std::invalid_argument("Context size must be between 512 and 131072.");
  if (historyTurnLimit < 0 || historyTurnLimit > 100)
    throw std::invalid_argument(
        "Conversation history limit must be between 0 and 100 turns.");
}

nlohmann::json ModelProfile::toJson() const {
  validate();
  return {{"temperature", temperature},
          {"max_tokens", maxTokens},
          {"context_size", contextSize},
          {"history_turn_limit", historyTurnLimit},
          {"tool_mode", toString(toolMode)},
          {"thinking", thinking}};
}

ModelProfile ModelProfile::fromJson(const nlohmann::json &value) {
  if (!value.is_object())
    throw std::invalid_argument("Model profile must be a JSON object.");
  ModelProfile profile;
  profile.temperature = value.value("temperature", profile.temperature);
  profile.maxTokens = value.value("max_tokens", profile.maxTokens);
  profile.contextSize = value.value("context_size", profile.contextSize);
  profile.historyTurnLimit =
      value.value("history_turn_limit", profile.historyTurnLimit);
  profile.toolMode = toolCallingModeFromString(
      value.value("tool_mode", toString(profile.toolMode)));
  profile.thinking = value.value("thinking", profile.thinking);
  profile.validate();
  return profile;
}

std::string toString(ToolCallingMode mode) {
  switch (mode) {
  case ToolCallingMode::Auto:
    return "auto";
  case ToolCallingMode::Native:
    return "native";
  case ToolCallingMode::Structured:
    return "structured";
  case ToolCallingMode::Off:
    return "off";
  }
  throw std::invalid_argument("Unknown tool-calling mode.");
}

ToolCallingMode toolCallingModeFromString(const std::string &value) {
  if (value == "auto")
    return ToolCallingMode::Auto;
  if (value == "native")
    return ToolCallingMode::Native;
  if (value == "structured")
    return ToolCallingMode::Structured;
  if (value == "off")
    return ToolCallingMode::Off;
  throw std::invalid_argument("Tool mode must be auto, native, structured, or off.");
}

} // namespace aegis
