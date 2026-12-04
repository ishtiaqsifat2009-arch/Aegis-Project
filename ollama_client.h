#pragma once

#include "model_profile.h"

#include <nlohmann/json.hpp>

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aegis {

struct OllamaConfig {
  std::string endpoint = "http://127.0.0.1:11434";
  std::string model = "gpt-oss:20b";
  ModelProfile profile;
  std::map<std::string, ModelProfile> profiles;
  long timeoutSeconds = 120;
};

struct OllamaModel {
  std::string name;
  unsigned long long size = 0;
  std::string parameterSize;
  std::optional<long> contextLength;
  std::vector<std::string> capabilities;
  bool capabilitiesKnown = false;
  bool supportsTools = false;
};

class OllamaClient {
public:
  explicit OllamaClient(OllamaConfig config);

  const OllamaConfig &config() const;
  void setConfig(OllamaConfig config);
  std::vector<OllamaModel> listModels() const;
  nlohmann::json chat(const nlohmann::json &messages,
                      const nlohmann::json &tools,
                      const nlohmann::json &format = nullptr) const;

private:
  OllamaConfig config_;
};

} // namespace aegis
