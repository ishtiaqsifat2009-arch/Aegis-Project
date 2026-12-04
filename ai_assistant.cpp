#include "ai_assistant.h"
#include "atomic_file.h"

#include <fstream>
#include <stdexcept>
#include <utility>

namespace aegis {
namespace {

const char *CONFIG_PATH = "aegis_ai_config.json";
const char *HISTORY_PATH = "aegis_ai_history.json";
const size_t MAX_TOOL_ROUNDS = 8;
const size_t MAX_TOOL_CALLS_PER_RESPONSE = 16;

} // namespace

AiAssistant::AiAssistant(AegisToolHost &host)
    : config_(), client_(config_), tools_(host),
      messages_(nlohmann::json::array()) {
  loadConfiguration();
  client_.setConfig(config_);
  loadHistory();
  if (messages_.empty())
    messages_.push_back({{"role", "system"}, {"content", systemPrompt()}});
}

const OllamaConfig &AiAssistant::config() const { return config_; }

const std::vector<std::string> &AiAssistant::notices() const {
  return notices_;
}

std::string AiAssistant::systemPrompt() {
  return "You are Aegis, a concise local productivity assistant inside the "
         "Aegis C++ terminal app. Help users with ordinary questions and "
         "their tasks, study tracking, timers, and study planning. The "
         "available Aegis tools are add_task(description), list_tasks(), "
         "complete_task(id), get_study_minutes(), "
         "add_study_minutes(minutes), start_timer(duration_seconds), and "
         "get_productivity_status(). Use tools only when needed and only "
         "when the user clearly requested the corresponding action or asks "
         "for current Aegis data. Ask a concise follow-up before acting if "
         "the target or amount is ambiguous. Do not invent task or study "
         "data. Never claim an action happened unless the tool result "
         "confirms success; mention tool errors or persistence warnings "
         "accurately. Completing a task, logging study time, adding a task, "
         "and starting a timer require clear user intent. Use task and "
         "productivity tools together for recommendations; whenever asked "
         "what to work on next, refresh both the pending task list and "
         "productivity status before recommending. Keep replies direct, "
         "useful, and readable.";
}

void AiAssistant::loadConfiguration() {
  std::ifstream file(CONFIG_PATH);
  if (!file)
    return;
  try {
    const nlohmann::json stored = nlohmann::json::parse(file);
    if (!stored.is_object())
      throw std::runtime_error("configuration root must be a JSON object");
    config_.endpoint =
        stored.value("endpoint", config_.endpoint);
    config_.model = stored.value("model", config_.model);
    config_.temperature = stored.value("temperature", config_.temperature);
    config_.maxTokens = stored.value("max_tokens", config_.maxTokens);
    config_.timeoutSeconds =
        stored.value("timeout_seconds", config_.timeoutSeconds);
    client_.setConfig(config_);
  } catch (const std::exception &error) {
    config_ = OllamaConfig{};
    notices_.push_back(std::string("AI configuration ignored: ") +
                       error.what() + ". Using local defaults.");
  }
}

void AiAssistant::saveConfiguration() const {
  const nlohmann::json stored = {
      {"endpoint", config_.endpoint},
      {"model", config_.model},
      {"temperature", config_.temperature},
      {"max_tokens", config_.maxTokens},
      {"timeout_seconds", config_.timeoutSeconds}};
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
            (calls.is_array() && calls.size() > MAX_TOOL_CALLS_PER_RESPONSE))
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
                       {{"role", "system"}, {"content", systemPrompt()}});
    else
      messages_.front()["content"] = systemPrompt();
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
  messages_.push_back({{"role", "user"}, {"content", message}});
  saveHistory();

  for (size_t round = 0; round < MAX_TOOL_ROUNDS; ++round) {
    const nlohmann::json response = client_.chat(messages_, tools_.definitions());
    nlohmann::json assistantMessage = response.at("message");
    if (!assistantMessage.contains("role") ||
        assistantMessage.at("role") != "assistant")
      throw std::runtime_error("Ollama returned a message with an invalid role.");
    if (!assistantMessage.contains("content") ||
        !assistantMessage.at("content").is_string())
      throw std::runtime_error("Ollama returned a message with invalid content.");

    nlohmann::json toolCalls = nlohmann::json::array();
    if (assistantMessage.contains("tool_calls") &&
        !assistantMessage.at("tool_calls").is_null()) {
      if (!assistantMessage.at("tool_calls").is_array())
        throw std::runtime_error("Ollama returned malformed tool calls.");
      toolCalls = assistantMessage.at("tool_calls");
    }
    if (toolCalls.size() > MAX_TOOL_CALLS_PER_RESPONSE)
      throw std::runtime_error("Ollama returned too many tool calls in one response.");
    for (auto &call : toolCalls) {
      if (!call.is_object() || !call.contains("function") ||
          !call.at("function").is_object() ||
          !call.at("function").contains("name") ||
          !call.at("function").at("name").is_string() ||
          !call.at("function").contains("arguments"))
        throw std::runtime_error("Ollama returned a malformed tool call.");
      const auto &arguments = call.at("function").at("arguments");
      if (arguments.is_string()) {
        try {
          nlohmann::json parsedArguments =
              nlohmann::json::parse(arguments.get<std::string>());
          if (!parsedArguments.is_object())
            throw std::runtime_error("Tool arguments must be a JSON object.");
          call["function"]["arguments"] = std::move(parsedArguments);
        } catch (const nlohmann::json::exception &error) {
          throw std::runtime_error(std::string("Ollama returned malformed tool arguments: ") +
                                   error.what());
        }
      } else if (!arguments.is_object()) {
        throw std::runtime_error("Tool arguments must be a JSON object.");
      }
    }

    const std::string content =
        assistantMessage.value("content", std::string());
    if (toolCalls.empty() && content.empty())
      throw std::runtime_error("Ollama returned an empty assistant response.");
    if (toolCalls.empty())
      assistantMessage.erase("tool_calls");
    else
      assistantMessage["tool_calls"] = toolCalls;

    messages_.push_back(assistantMessage);
    saveHistory();

    if (toolCalls.empty())
      return content;

    for (const auto &call : toolCalls) {
      std::string toolName = "unknown";
      nlohmann::json result;
      try {
        if (!call.is_object() || !call.contains("function") ||
            !call.at("function").is_object())
          throw std::invalid_argument("Tool call has no function object.");
        const auto &function = call.at("function");
        if (!function.contains("name") || !function.at("name").is_string())
          throw std::invalid_argument("Tool call has no function name.");
        toolName = function.at("name").get<std::string>();
        if (!function.contains("arguments"))
          throw std::invalid_argument("Tool call has no arguments.");
        nlohmann::json arguments = function.at("arguments");
        if (arguments.is_string())
          arguments = nlohmann::json::parse(arguments.get<std::string>());
        if (onToolCall)
          onToolCall(toolName);
        result = tools_.execute(toolName, arguments);
      } catch (const std::exception &error) {
        result = {{"success", false}, {"error", error.what()}};
      }

      messages_.push_back({{"role", "tool"},
                           {"tool_name", toolName},
                           {"content", result.dump()}});
      saveHistory();
    }
  }
  throw std::runtime_error(
      "The assistant reached its tool-call limit. Please continue with a new message.");
}

void AiAssistant::clearConversation() {
  messages_ = nlohmann::json::array(
      {{{"role", "system"}, {"content", systemPrompt()}}});
  saveHistory();
}

void AiAssistant::changeModel(const std::string &model) {
  if (model.empty())
    throw std::invalid_argument("Model name cannot be empty.");
  const OllamaConfig previous = config_;
  OllamaConfig updated = config_;
  updated.model = model;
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

} // namespace aegis
