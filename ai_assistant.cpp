#include "ai_assistant.h"
#include "atomic_file.h"
#include "conversation_history.h"
#include "model_compatibility.h"

#include <algorithm>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

namespace aegis {
namespace {

const char *CONFIG_PATH = "aegis_ai_config.json";
const char *HISTORY_PATH = "aegis_ai_history.json";
const size_t MAX_TOOL_ROUNDS = 4;
const size_t MAX_TOOL_CALLS_PER_RESPONSE = 4;
const size_t MAX_TOOL_CALLS_PER_TURN = 8;
const size_t MAX_STORED_TOOL_CALLS = 16;
const size_t MAX_INVALID_RESPONSE_RETRIES = 1;

} // namespace

AiAssistant::AiAssistant(AegisToolHost &host)
    : config_(), client_(config_), tools_(host),
      messages_(nlohmann::json::array()) {
  loadConfiguration();
  client_.setConfig(config_);
  loadHistory();
  if (messages_.empty())
    messages_.push_back(
        {{"role", "system"},
         {"content", ModelCompatibility::systemPrompt(
                        ToolCallingMode::Native, tools_.definitions())}});
}

const OllamaConfig &AiAssistant::config() const { return config_; }

const std::vector<std::string> &AiAssistant::notices() const {
  return notices_;
}

std::vector<std::string> AiAssistant::takeNotices() {
  std::vector<std::string> result = std::move(notices_);
  notices_.clear();
  return result;
}

std::vector<OllamaModel> AiAssistant::refreshModels() {
  models_ = client_.listModels();
  modelsLoaded_ = true;
  return models_;
}

void AiAssistant::loadConfiguration() {
  std::ifstream file(CONFIG_PATH);
  if (!file)
    return;
  try {
    const nlohmann::json stored = nlohmann::json::parse(file);
    if (!stored.is_object())
      throw std::runtime_error("configuration root must be a JSON object");
    config_.endpoint = stored.value("endpoint", config_.endpoint);
    config_.model = stored.value("model", config_.model);
    config_.timeoutSeconds = stored.value("timeout_seconds",
                                          config_.timeoutSeconds);

    if (stored.contains("profiles")) {
      if (!stored.at("profiles").is_object())
        throw std::runtime_error("model profiles must be a JSON object");
      for (auto it = stored.at("profiles").begin();
           it != stored.at("profiles").end(); ++it)
        config_.profiles.emplace(it.key(), ModelProfile::fromJson(it.value()));
    }

    const bool hasLegacyProfile = stored.contains("temperature") ||
                                  stored.contains("max_tokens") ||
                                  stored.contains("context_size") ||
                                  stored.contains("history_turn_limit") ||
                                  stored.contains("tool_mode") ||
                                  stored.contains("thinking");
    if (hasLegacyProfile && config_.profiles.count(config_.model) == 0) {
      nlohmann::json oldProfile = nlohmann::json::object();
      for (const char *key : {"temperature", "max_tokens", "context_size",
                              "history_turn_limit", "tool_mode", "thinking"}) {
        if (stored.contains(key))
          oldProfile[key] = stored.at(key);
      }
      config_.profiles.emplace(config_.model,
                               ModelProfile::fromJson(oldProfile));
    }
    const auto activeProfile = config_.profiles.find(config_.model);
    config_.profile = activeProfile == config_.profiles.end()
                          ? ModelProfile{}
                          : activeProfile->second;
    config_.profiles[config_.model] = config_.profile;
    client_.setConfig(config_);
  } catch (const std::exception &error) {
    config_ = OllamaConfig{};
    notices_.push_back(std::string("AI configuration ignored: ") +
                       error.what() + ". Using local defaults.");
  }
}

void AiAssistant::saveConfiguration() const {
  nlohmann::json profiles = nlohmann::json::object();
  for (const auto &profile : config_.profiles)
    profiles[profile.first] = profile.second.toJson();
  profiles[config_.model] = config_.profile.toJson();
  const nlohmann::json stored = {
      {"endpoint", config_.endpoint},
      {"model", config_.model},
      {"temperature", config_.profile.temperature},
      {"max_tokens", config_.profile.maxTokens},
      {"context_size", config_.profile.contextSize},
      {"history_turn_limit", config_.profile.historyTurnLimit},
      {"tool_mode", toString(config_.profile.toolMode)},
      {"thinking", config_.profile.thinking},
      {"timeout_seconds", config_.timeoutSeconds},
      {"profiles", std::move(profiles)}};
  aegis::writeFileAtomically(CONFIG_PATH, stored.dump(2) + "\n");
}

void AiAssistant::loadHistory() {
  std::ifstream file(HISTORY_PATH);
  if (!file)
    return;
  try {
    const nlohmann::json stored = nlohmann::json::parse(file);
    if (!stored.is_array())
      throw std::runtime_error("conversation history must be a JSON array");
    for (const auto &message : stored) {
      if (!message.is_object() || !message.contains("role") ||
          !message.at("role").is_string() ||
          !message.contains("content") || !message.at("content").is_string())
        throw std::runtime_error("conversation history contains an invalid message");
      const std::string role = message.at("role").get<std::string>();
      if (role != "system" && role != "user" && role != "assistant" &&
          role != "tool")
        throw std::runtime_error("conversation history contains an unknown role");
      if (role == "tool" &&
          (!message.contains("tool_name") || !message.at("tool_name").is_string()))
        throw std::runtime_error("conversation history contains an invalid tool result");
      if (message.contains("tool_calls")) {
        const auto &calls = message.at("tool_calls");
        if (role != "assistant" ||
            (!calls.is_null() && !calls.is_array()) ||
            (calls.is_array() && calls.size() > MAX_STORED_TOOL_CALLS))
          throw std::runtime_error("conversation history contains invalid tool calls");
        for (const auto &call : calls) {
          if (!call.is_object() || !call.contains("function") ||
              !call.at("function").is_object() ||
              !call.at("function").contains("name") ||
              !call.at("function").at("name").is_string() ||
              !call.at("function").contains("arguments") ||
              !call.at("function").at("arguments").is_object())
            throw std::runtime_error("conversation history contains a malformed tool call");
        }
      }
    }
    messages_ = stored;
    if (messages_.empty() || messages_.front().value("role", "") != "system")
      messages_.insert(messages_.begin(),
                       {{"role", "system"},
                        {"content", ModelCompatibility::systemPrompt(
                                       ToolCallingMode::Native,
                                       tools_.definitions())}});
  } catch (const std::exception &error) {
    messages_ = nlohmann::json::array();
    notices_.push_back(std::string("AI conversation history could not be loaded: ") +
                       error.what() + ". Starting a new conversation.");
  }
}

void AiAssistant::saveHistory() const {
  aegis::writeFileAtomically(HISTORY_PATH, messages_.dump(2) + "\n");
}

std::string AiAssistant::sendMessage(
    const std::string &message,
    const std::function<void(const std::string &)> &onToolCall) {
  if (message.empty())
    throw std::invalid_argument("Message cannot be empty.");

  const ToolCallingMode mode = resolveToolMode();
  const nlohmann::json definitions =
      mode == ToolCallingMode::Native ? tools_.definitions()
                                      : nlohmann::json::array();
  messages_.front()["content"] =
      ModelCompatibility::systemPrompt(mode, tools_.definitions());
  std::size_t droppedTurns = 0;
  messages_ = trimConversationTurns(
      messages_, static_cast<std::size_t>(config_.profile.historyTurnLimit),
      droppedTurns);
  if (droppedTurns != 0)
    notices_.push_back("Trimmed " + std::to_string(droppedTurns) +
                       " older conversation turn(s) to fit this model profile.");
  messages_.push_back({{"role", "user"}, {"content", message}});
  saveHistory();

  std::size_t toolRounds = 0;
  std::size_t totalToolCalls = 0;
  std::size_t invalidResponseRetries = 0;
  std::set<std::string> executedCalls;
  std::set<std::string> successfulTools;
  std::map<std::string, nlohmann::json> toolResults;
  const std::vector<std::string> expectedTools =
      ModelCompatibility::expectedToolsForRequest(message);
  for (;;) {
    const nlohmann::json format =
        mode == ToolCallingMode::Structured
            ? ModelCompatibility::structuredDecisionSchema(tools_.definitions())
            : nlohmann::json(nullptr);
    const nlohmann::json response =
        client_.chat(messages_, definitions, format);
    if (!response.contains("message") || !response.at("message").is_object())
      throw std::runtime_error("Ollama response did not contain a chat message.");

    const nlohmann::json assistantMessage = response.at("message");
    ModelTurn turn;
    try {
      turn = ModelCompatibility::parseResponse(assistantMessage, mode, tools_);
      if (turn.toolCalls.empty() && turn.content.empty())
        throw std::runtime_error("Ollama returned an empty assistant response.");
    } catch (const std::exception &error) {
      if (invalidResponseRetries++ >= MAX_INVALID_RESPONSE_RETRIES)
        throw;
      messages_.push_back(
          {{"role", "user"},
           {"content",
            std::string("Your previous response was rejected: ") + error.what() +
                " Retry once using the exact response format and tool "
                "signatures in the system instructions. For tool calls, use "
                "only that tool's required argument names and types. For a "
                "final response, set name to an empty string and arguments "
                "to an empty object. Do not claim that a tool ran."}});
      saveHistory();
      continue;
    }

    if (turn.needsStructuredArguments) {
      if (turn.toolCalls.size() != 1)
        throw std::runtime_error(
            "Structured mode must select exactly one tool at a time.");
      const std::string toolName = turn.toolCalls.front().name;
      nlohmann::json argumentMessages = messages_;
      argumentMessages.push_back(assistantMessage);
      argumentMessages.push_back(
          {{"role", "user"},
           {"content", "Return only the JSON arguments object for the selected "
                       "tool '" +
                           toolName +
                           "'. Use the original request and the tool's required "
                           "argument names and types. Do not select another "
                           "tool or add explanatory text."}});
      const nlohmann::json argumentSchema =
          ModelCompatibility::structuredArgumentsSchema(tools_.definitions(),
                                                        toolName);
      bool argumentsReady = false;
      for (std::size_t retry = 0;
           retry <= MAX_INVALID_RESPONSE_RETRIES && !argumentsReady; ++retry) {
        const nlohmann::json argumentResponse =
            client_.chat(argumentMessages, nlohmann::json::array(),
                         argumentSchema);
        if (!argumentResponse.contains("message") ||
            !argumentResponse.at("message").is_object())
          throw std::runtime_error(
              "Ollama returned no message while generating tool arguments.");
        try {
          turn.toolCalls.front().arguments =
              ModelCompatibility::parseStructuredArguments(
                  argumentResponse.at("message"), toolName, tools_);
          argumentsReady = true;
        } catch (const std::exception &error) {
          if (retry == MAX_INVALID_RESPONSE_RETRIES)
            throw;
          argumentMessages.push_back(
              {{"role", "user"},
               {"content", std::string("The arguments were rejected: ") +
                               error.what() +
                               " Return a corrected JSON object only."}});
        }
      }
    }

    if (turn.toolCalls.empty()) {
      std::string finalContent = turn.content;
      for (const std::string &expectedTool : expectedTools) {
        if (successfulTools.find(expectedTool) != successfulTools.end())
          continue;
        const auto result = toolResults.find(expectedTool);
        if (result != toolResults.end() && result->second.is_object() &&
            result->second.value("cancelled", false)) {
          finalContent =
              "That task was not completed because terminal confirmation was "
              "not granted.";
        } else if (result != toolResults.end() &&
                   result->second.is_object() &&
                   result->second.contains("error") &&
                   result->second.at("error").is_string()) {
          finalContent = "Aegis could not confirm the requested action: " +
                         result->second.at("error").get<std::string>();
        } else {
          finalContent =
              "I could not verify that request using an Aegis tool, so I "
              "cannot claim it succeeded. Check the selected tool mode in "
              "settings or try again.";
        }
        break;
      }
      messages_.push_back({{"role", "assistant"}, {"content", finalContent}});
      saveHistory();
      return finalContent;
    }

    if (mode == ToolCallingMode::Off)
      throw std::runtime_error("The selected model profile has tools disabled.");
    if (turn.toolCalls.size() > MAX_TOOL_CALLS_PER_RESPONSE ||
        totalToolCalls + turn.toolCalls.size() > MAX_TOOL_CALLS_PER_TURN) {
      messages_.push_back(
          {{"role", "assistant"},
           {"content", "I stopped because this request exceeded Aegis's tool-call limit."}});
      saveHistory();
      throw std::runtime_error(
          "The assistant exceeded the per-response or per-turn tool-call limit.");
    }
    if (toolRounds >= MAX_TOOL_ROUNDS) {
      messages_.push_back(
          {{"role", "assistant"},
           {"content", "I stopped because this request exceeded Aegis's tool-call round limit."}});
      saveHistory();
      throw std::runtime_error(
          "The assistant reached its tool-call round limit. Continue with a new message.");
    }

    ++toolRounds;
    totalToolCalls += turn.toolCalls.size();
    messages_.push_back(assistantMessage);
    saveHistory();

    for (const ModelToolCall &call : turn.toolCalls) {
      if (onToolCall)
        onToolCall(call.name);
      const std::string callKey = call.name + ":" + call.arguments.dump();
      nlohmann::json result;
      if (!executedCalls.insert(callKey).second) {
        result = {{"success", false},
                  {"error", "Repeated identical tool call was not executed."}};
      } else {
        try {
          result = tools_.execute(call.name, call.arguments);
        } catch (const std::exception &error) {
          result = {{"success", false}, {"error", error.what()}};
        }
      }
      toolResults[call.name] = result;
      if (result.is_object() && result.contains("success") &&
          result.at("success").is_boolean() &&
          result.at("success").get<bool>())
        successfulTools.insert(call.name);
      messages_.push_back({{"role", "tool"},
                           {"tool_name", call.name},
                           {"content", result.dump()}});
      saveHistory();
    }
  }
}

void AiAssistant::clearConversation() {
  const ToolCallingMode mode = config_.profile.toolMode ==
                                       ToolCallingMode::Structured
                                   ? ToolCallingMode::Structured
                                   : ToolCallingMode::Native;
  messages_ = nlohmann::json::array(
      {{{"role", "system"},
        {"content",
         ModelCompatibility::systemPrompt(mode, tools_.definitions())}}});
  saveHistory();
}

void AiAssistant::changeModel(const std::string &model) {
  if (model.empty())
    throw std::invalid_argument("Model name cannot be empty.");
  const OllamaConfig previous = config_;
  OllamaConfig updated = config_;
  updated.profiles[updated.model] = updated.profile;
  updated.model = model;
  const auto profile = updated.profiles.find(model);
  updated.profile = profile == updated.profiles.end() ? ModelProfile{}
                                                       : profile->second;
  updated.profiles[model] = updated.profile;
  client_.setConfig(updated);
  config_ = std::move(updated);
  try {
    saveConfiguration();
  } catch (const std::exception &) {
    config_ = previous;
    client_.setConfig(previous);
    throw;
  }
}

void AiAssistant::updateProfile(const ModelProfile &profile) {
  profile.validate();
  const OllamaConfig previous = config_;
  OllamaConfig updated = config_;
  updated.profile = profile;
  updated.profiles[updated.model] = profile;
  client_.setConfig(updated);
  config_ = std::move(updated);
  try {
    saveConfiguration();
  } catch (const std::exception &) {
    config_ = previous;
    client_.setConfig(previous);
    throw;
  }
}

ToolCallingMode AiAssistant::resolveToolMode() {
  if (config_.profile.toolMode != ToolCallingMode::Auto)
    return config_.profile.toolMode;
  const std::vector<OllamaModel> models = refreshModels();
  const auto model = std::find_if(
      models.begin(), models.end(), [this](const OllamaModel &candidate) {
        return candidate.name == config_.model;
      });
  if (model == models.end())
    throw std::runtime_error("Selected Ollama model '" + config_.model +
                             "' is not installed. Use settings to select an "
                             "installed model; Aegis will not switch models automatically.");
  return ModelCompatibility::resolveMode(config_.profile.toolMode, *model);
}

} // namespace aegis
