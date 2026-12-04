#pragma once

#include "model_profile.h"
#include "ollama_client.h"

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

namespace aegis {

class AegisToolRegistry;

struct ModelToolCall {
  std::string name;
  nlohmann::json arguments;
};

struct ModelTurn {
  std::string content;
  std::vector<ModelToolCall> toolCalls;
  bool needsStructuredArguments = false;
};

class ModelCompatibility {
public:
  static ToolCallingMode resolveMode(ToolCallingMode requested,
                                     const OllamaModel &model);
  static std::string systemPrompt(ToolCallingMode mode,
                                  const nlohmann::json &definitions);
  static nlohmann::json structuredDecisionSchema(
      const nlohmann::json &definitions);
  static nlohmann::json structuredArgumentsSchema(
      const nlohmann::json &definitions, const std::string &name);
  static nlohmann::json parseStructuredArguments(
      const nlohmann::json &message, const std::string &name,
      const AegisToolRegistry &registry);
  static ModelTurn parseResponse(const nlohmann::json &message,
                                 ToolCallingMode mode,
                                 const AegisToolRegistry &registry);
  static std::vector<std::string>
  expectedToolsForRequest(const std::string &message);
};

} // namespace aegis
