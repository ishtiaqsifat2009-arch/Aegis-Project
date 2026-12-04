#include "ai_assistant.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

#include <unistd.h>

namespace {

class MockHost : public aegis::AegisToolHost {
public:
  nlohmann::json addTask(const std::string &) override {
    return {{"success", true}};
  }
  nlohmann::json listTasks() const override {
    return {{"success", true}};
  }
  nlohmann::json completeTask(int) override {
    return {{"success", true}};
  }
  nlohmann::json getStudyMinutes() const override {
    return {{"success", true}};
  }
  nlohmann::json addStudyMinutes(int) override {
    return {{"success", true}};
  }
  nlohmann::json startTimer(int) override {
    return {{"success", true}};
  }
  nlohmann::json productivityStatus() const override {
    return {{"success", true}};
  }
};

class IsolatedDirectory {
public:
  IsolatedDirectory()
      : original_(std::filesystem::current_path()),
        path_(std::filesystem::temp_directory_path() /
              ("aegis-settings-" +
               std::to_string(std::chrono::steady_clock::now()
                                  .time_since_epoch()
                                  .count()) +
               "-" + std::to_string(getpid()))) {
    std::filesystem::create_directory(path_);
    std::filesystem::current_path(path_);
  }

  ~IsolatedDirectory() {
    std::error_code error;
    std::filesystem::current_path(original_, error);
    std::filesystem::remove(path_ / "aegis_ai_config.json", error);
    std::filesystem::remove(path_ / "aegis_ai_history.json", error);
    std::filesystem::remove(path_, error);
  }

private:
  std::filesystem::path original_;
  std::filesystem::path path_;
};

void require(bool condition, const std::string &message) {
  if (!condition)
    throw std::runtime_error(message);
}

} // namespace

int main() {
  try {
    IsolatedDirectory directory;
    {
      std::ofstream legacy("aegis_ai_config.json");
      legacy << R"({"endpoint":"http://127.0.0.1:11434",)"
                R"("model":"legacy:model","temperature":0.7,)"
                R"("max_tokens":700,"timeout_seconds":120})";
    }

    MockHost host;
    {
      aegis::AiAssistant assistant(host);
      require(assistant.config().model == "legacy:model" &&
                  assistant.config().profile.temperature == 0.7 &&
                  assistant.config().profile.maxTokens == 700,
              "Legacy AI configuration was not migrated.");

      aegis::ModelProfile legacyProfile = assistant.config().profile;
      legacyProfile.contextSize = 8192;
      legacyProfile.historyTurnLimit = 3;
      legacyProfile.toolMode = aegis::ToolCallingMode::Structured;
      assistant.updateProfile(legacyProfile);

      assistant.changeModel("qwen3.5:4b");
      require(assistant.config().profile.temperature == 0.2 &&
                  assistant.config().profile.toolMode ==
                      aegis::ToolCallingMode::Auto,
              "A newly selected model did not receive a separate profile.");
      aegis::ModelProfile qwenProfile = assistant.config().profile;
      qwenProfile.temperature = 0.1;
      qwenProfile.toolMode = aegis::ToolCallingMode::Native;
      assistant.updateProfile(qwenProfile);
    }

    {
      aegis::AiAssistant restored(host);
      require(restored.config().model == "qwen3.5:4b" &&
                  restored.config().profile.temperature == 0.1 &&
                  restored.config().profile.toolMode ==
                      aegis::ToolCallingMode::Native,
              "Selected model/profile did not survive assistant restart.");
      restored.changeModel("legacy:model");
      require(restored.config().profile.temperature == 0.7 &&
                  restored.config().profile.contextSize == 8192 &&
                  restored.config().profile.toolMode ==
                      aegis::ToolCallingMode::Structured,
              "Switching back did not restore the previous model profile.");
    }

    std::cout << "Model selection, profile persistence, and legacy migration passed.\n";
  } catch (const std::exception &error) {
    std::cerr << "Assistant settings test failed: " << error.what() << '\n';
    return 1;
  }
}
