#include "aegis_tools.h"
#include "conversation_history.h"
#include "model_compatibility.h"
#include "model_profile.h"

#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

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

void require(bool condition, const std::string &message) {
  if (!condition)
    throw std::runtime_error(message);
}

template <typename Callback>
void requireRejected(Callback callback, const std::string &message) {
  try {
    callback();
  } catch (const std::exception &) {
    return;
  }
  throw std::runtime_error(message);
}

nlohmann::json nativeCall(const std::string &name,
                          const nlohmann::json &arguments) {
  return {{"role", "assistant"},
          {"content", ""},
          {"tool_calls",
           nlohmann::json::array(
               {{{"function",
                  {{"name", name}, {"arguments", arguments}}}}})}};
}

} // namespace

int main() {
  try {
    MockHost host;
    aegis::AegisToolRegistry registry(host);

    aegis::OllamaModel model;
    model.capabilitiesKnown = true;
    model.supportsTools = true;
    require(aegis::ModelCompatibility::resolveMode(
                aegis::ToolCallingMode::Auto, model) ==
                aegis::ToolCallingMode::Native,
            "Auto mode did not select advertised native tools.");
    model.supportsTools = false;
    require(aegis::ModelCompatibility::resolveMode(
                aegis::ToolCallingMode::Auto, model) ==
                aegis::ToolCallingMode::Structured,
            "Auto mode did not select structured output when tools are absent.");
    model.capabilitiesKnown = false;
    requireRejected(
        [&] {
          aegis::ModelCompatibility::resolveMode(
              aegis::ToolCallingMode::Auto, model);
        },
        "Auto mode silently guessed with unknown model capabilities.");

    require(aegis::ModelCompatibility::expectedToolsForRequest(
                "Add calculus revision to my tasks.") ==
                std::vector<std::string>{"add_task"},
            "A clear task mutation was not recognized for the safety gate.");
    require(aegis::ModelCompatibility::expectedToolsForRequest(
                "How much have I studied?") ==
                std::vector<std::string>{"get_study_minutes"},
            "A current study-data question was not recognized.");
    require(aegis::ModelCompatibility::expectedToolsForRequest(
                "How do I add a task?").empty(),
            "A general how-to question was incorrectly treated as an action.");
    require(aegis::ModelCompatibility::expectedToolsForRequest(
                "What should I work on next?") ==
                (std::vector<std::string>{"get_productivity_status",
                                          "list_tasks"}),
            "A recommendation request did not require fresh task and status data.");

    const auto definitions = registry.definitions();
    for (const auto &definition : definitions) {
      require(definition.at("function").at("parameters").at("properties")
                  .is_object() &&
                  definition.at("function").at("parameters").at("required")
                      .is_array(),
              "Tool schema contains invalid empty parameter containers.");
    }
    const auto schema =
        aegis::ModelCompatibility::structuredDecisionSchema(definitions);
    require(schema.at("properties").at("name").at("enum").size() ==
                definitions.size() + 1 &&
                schema.at("properties").at("type").at("enum").size() == 2,
            "Structured schema omitted registered actions or response types.");

    auto turn = aegis::ModelCompatibility::parseResponse(
        {{"role", "assistant"},
         {"content",
          R"({"type":"tool_call","content":"","name":"add_task"})"}},
        aegis::ToolCallingMode::Structured, registry);
    require(turn.toolCalls.size() == 1 &&
                turn.toolCalls.front().name == "add_task" &&
                turn.needsStructuredArguments,
            "Valid structured tool decision was not parsed.");
    turn.toolCalls.front().arguments =
        aegis::ModelCompatibility::parseStructuredArguments(
            {{"role", "assistant"},
             {"content", R"({"description":"Review algebra"})"}},
            "add_task", registry);
    require(turn.toolCalls.front().arguments.at("description") ==
                "Review algebra",
            "Valid constrained tool arguments were not parsed.");

    turn = aegis::ModelCompatibility::parseResponse(
        {{"role", "assistant"},
         {"content",
          R"({"type":"final","content":"Ready.","name":""})"}},
        aegis::ToolCallingMode::Structured, registry);
    require(turn.toolCalls.empty() && turn.content == "Ready.",
            "Valid structured final response was not parsed.");

    requireRejected(
        [&] {
          aegis::ModelCompatibility::parseResponse(
              {{"role", "assistant"},
               {"content", "Here is a tool call: {\"name\":\"add_task\"}"}},
              aegis::ToolCallingMode::Structured, registry);
        },
        "Ordinary text containing JSON was treated as a tool call.");
    requireRejected(
        [&] {
          aegis::ModelCompatibility::parseResponse(
              {{"role", "assistant"},
               {"content",
                R"({"type":"tool_call","content":"","name":"run_shell"})"}},
              aegis::ToolCallingMode::Structured, registry);
        },
        "An unregistered structured tool was accepted.");
    requireRejected(
        [&] {
          aegis::ModelCompatibility::parseStructuredArguments(
              {{"role", "assistant"},
               {"content", R"({"description":"x","extra":true})"}},
              "add_task", registry);
        },
        "Unexpected structured tool arguments were accepted.");
    requireRejected(
        [&] {
          aegis::ModelCompatibility::parseStructuredArguments(
              {{"role", "assistant"},
               {"content", R"({"minutes":"25"})"}},
              "add_study_minutes", registry);
        },
        "A string was accepted for an integer tool argument.");
    requireRejected(
        [&] {
          aegis::ModelCompatibility::parseStructuredArguments(
              {{"role", "assistant"},
               {"content", R"({"minutes":10081})"}},
              "add_study_minutes", registry);
        },
        "Out-of-range structured tool arguments were accepted.");

    turn = aegis::ModelCompatibility::parseResponse(
        nativeCall("get_study_minutes", nlohmann::json::object()),
        aegis::ToolCallingMode::Native, registry);
    require(turn.toolCalls.size() == 1 &&
                turn.toolCalls.front().name == "get_study_minutes",
            "Valid native tool call was not parsed.");
    requireRejected(
        [&] {
          aegis::ModelCompatibility::parseResponse(
              nativeCall("unknown_tool", nlohmann::json::object()),
              aegis::ToolCallingMode::Native, registry);
        },
        "Unknown native tool call was accepted.");
    requireRejected(
        [&] {
          aegis::ModelCompatibility::parseResponse(
              nativeCall("list_tasks", nlohmann::json{{"extra", 1}}),
              aegis::ToolCallingMode::Native, registry);
        },
        "Unexpected native tool arguments were accepted.");

    aegis::ModelProfile profile;
    profile.temperature = 0.6;
    profile.maxTokens = 768;
    profile.contextSize = 8192;
    profile.historyTurnLimit = 5;
    profile.toolMode = aegis::ToolCallingMode::Structured;
    profile.thinking = true;
    const auto restoredProfile = aegis::ModelProfile::fromJson(profile.toJson());
    require(restoredProfile.toolMode == aegis::ToolCallingMode::Structured &&
                restoredProfile.thinking,
            "Model profile did not round-trip.");
    profile.contextSize = 100;
    requireRejected([&] { profile.validate(); },
                    "An invalid context size was accepted.");

    const nlohmann::json history = {
        {{"role", "system"}, {"content", "system"}},
        {{"role", "user"}, {"content", "old"}},
        {{"role", "assistant"},
         {"tool_calls",
          {{{"function",
             {{"name", "list_tasks"}, {"arguments", nlohmann::json::object()}}}}}}},
        {{"role", "tool"},
         {"tool_name", "list_tasks"},
         {"content", R"({"success":true})"}},
        {{"role", "assistant"}, {"content", "old result"}},
        {{"role", "user"}, {"content", "recent"}},
        {{"role", "assistant"},
         {"tool_calls",
          {{{"function",
             {{"name", "get_study_minutes"},
              {"arguments", nlohmann::json::object()}}}}}}},
        {{"role", "tool"},
         {"tool_name", "get_study_minutes"},
         {"content", R"({"success":true})"}}};
    std::size_t dropped = 0;
    const auto trimmed = aegis::trimConversationTurns(history, 1, dropped);
    require(dropped == 1 && trimmed.size() == 4 &&
                trimmed.at(1).at("content") == "recent" &&
                trimmed.at(2).contains("tool_calls") &&
                trimmed.at(3).at("role") == "tool",
            "History trimming split or discarded a recent tool-call/result pair.");
    const auto stateless = aegis::trimConversationTurns(history, 0, dropped);
    require(dropped == 2 && stateless.size() == 1 &&
                stateless.front().at("role") == "system",
            "A zero-turn history limit was not applied.");

    std::cout << "Model profile, compatibility, validation, and history tests passed.\n";
  } catch (const std::exception &error) {
    std::cerr << "Model support test failed: " << error.what() << '\n';
    return 1;
  }
}
