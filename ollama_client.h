#pragma once

#include <nlohmann/json.hpp>

#include <string>

namespace aegis {

struct OllamaConfig {
  std::string endpoint = "http://127.0.0.1:11434";
  std::string model = "gpt-oss:20b";
  double temperature = 0.4;
  int maxTokens = 2048;
  long timeoutSeconds = 120;
};

class OllamaClient {
public:
  explicit OllamaClient(OllamaConfig config);

  const OllamaConfig &config() const;
  void setConfig(OllamaConfig config);
  nlohmann::json chat(const nlohmann::json &messages,
                      const nlohmann::json &tools) const;

private:
  OllamaConfig config_;
};

} // namespace aegis
