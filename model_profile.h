#pragma once

#include <nlohmann/json.hpp>

#include <string>

namespace aegis {

enum class ToolCallingMode { Auto, Native, Structured, Off };

struct ModelProfile {
  double temperature = 0.2;
  int maxTokens = 512;
  int contextSize = 4096;
  int historyTurnLimit = 12;
  ToolCallingMode toolMode = ToolCallingMode::Auto;
  bool thinking = false;

  void validate() const;
  nlohmann::json toJson() const;
  static ModelProfile fromJson(const nlohmann::json &value);
};

std::string toString(ToolCallingMode mode);
ToolCallingMode toolCallingModeFromString(const std::string &value);

} // namespace aegis
