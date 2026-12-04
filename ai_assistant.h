#pragma once

#include "aegis_tools.h"
#include "ollama_client.h"

#include <functional>
#include <string>
#include <vector>

namespace aegis {

class AiAssistant {
public:
  explicit AiAssistant(AegisToolHost &host);

  const OllamaConfig &config() const;
  const std::vector<std::string> &notices() const;
  std::string sendMessage(const std::string &message,
                          const std::function<void(const std::string &)> &
                              onToolCall);
  void clearConversation();
  void changeModel(const std::string &model);

private:
  void loadConfiguration();
  void saveConfiguration() const;
  void loadHistory();
  void saveHistory() const;
  static std::string systemPrompt();

  OllamaConfig config_;
  OllamaClient client_;
  AegisToolRegistry tools_;
  nlohmann::json messages_;
  std::vector<std::string> notices_;
};

} // namespace aegis
