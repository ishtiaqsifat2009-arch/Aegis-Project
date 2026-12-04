#include "model_compatibility.h"

#include "aegis_tools.h"
#include "ollama_client.h"

#include <algorithm>
#include <cctype>
#include <set>
#include <stdexcept>

namespace aegis {
namespace {

std::string toolName(const nlohmann::json &definition) {
  return definition.at("function").at("name").get<std::string>();
}

std::string toolSignature(const nlohmann::json &definition) {
  const auto &function = definition.at("function");
  const auto &properties = function.at("parameters").at("properties");
  std::string result = function.at("name").get<std::string>() + "(";
  bool first = true;
  for (auto it = properties.begin(); it != properties.end(); ++it) {
    if (!first)
      result += ", ";
    first = false;
    result += it.key() + ": " +
              it.value().value("type", std::string("value"));
  }
  result += ")";
  return result;
}

nlohmann::json argumentsSchema(const nlohmann::json &definition) {
  return definition.at("function").at("parameters");
}

ModelTurn parseNative(const nlohmann::json &message,
                      const AegisToolRegistry &registry) {
  ModelTurn turn;
  turn.content = message.at("content").get<std::string>();
  if (!message.contains("tool_calls") || message.at("tool_calls").is_null())
    return turn;
  const auto &calls = message.at("tool_calls");
  if (!calls.is_array())
    throw std::runtime_error("Ollama returned malformed native tool calls.");

  for (const auto &call : calls) {
    if (!call.is_object() || !call.contains("function") ||
        !call.at("function").is_object())
      throw std::runtime_error("Ollama returned a malformed native tool call.");
    const auto &function = call.at("function");
    if (!function.contains("name") || !function.at("name").is_string() ||
        !function.contains("arguments"))
      throw std::runtime_error("Ollama returned a native tool call without arguments.");

    nlohmann::json arguments = function.at("arguments");
    if (arguments.is_string()) {
      try {
        arguments = nlohmann::json::parse(arguments.get<std::string>());
      } catch (const nlohmann::json::exception &error) {
        throw std::runtime_error(std::string("Malformed native tool arguments: ") +
                                 error.what());
      }
    }
    const std::string name = function.at("name").get<std::string>();
    registry.validate(name, arguments);
    turn.toolCalls.push_back({name, std::move(arguments)});
  }
  return turn;
}

ModelTurn parseStructured(const nlohmann::json &message,
                          const AegisToolRegistry &registry) {
  if (!message.contains("content") || !message.at("content").is_string())
    throw std::runtime_error("Structured response content must be a string.");

  nlohmann::json result;
  try {
    result = nlohmann::json::parse(message.at("content").get<std::string>());
  } catch (const nlohmann::json::exception &error) {
    throw std::runtime_error(std::string("Model did not return valid structured JSON: ") +
                             error.what());
  }
  if (!result.is_object() || !result.contains("type") ||
      !result.at("type").is_string())
    throw std::runtime_error("Structured response must have a string 'type'.");

  const std::string type = result.at("type").get<std::string>();
  if (result.size() != 3 || !result.contains("content") ||
      !result.at("content").is_string() || !result.contains("name") ||
      !result.at("name").is_string())
    throw std::runtime_error(
        "Structured decisions must contain exactly type, content, and name.");
  if (type == "final") {
    if (result.at("name") != "" ||
        result.at("content").get<std::string>().empty())
      throw std::runtime_error(
          "A final structured response must have text and an empty tool name.");
    ModelTurn turn;
    turn.content = result.at("content").get<std::string>();
    return turn;
  }
  const std::string name = result.at("name").get<std::string>();
  if (type != "tool_call" ||
      !result.at("content").get<std::string>().empty() ||
      !registry.hasTool(name))
    throw std::runtime_error(
        "Structured response must be a valid final response or tool call.");

  return ModelTurn{"", {{name, nlohmann::json::object()}}, true};
}

} // namespace

ToolCallingMode ModelCompatibility::resolveMode(ToolCallingMode requested,
                                                 const OllamaModel &model) {
  if (requested != ToolCallingMode::Auto)
    return requested;
  if (!model.capabilitiesKnown)
    throw std::runtime_error(
        "Ollama did not report model capabilities. Select native or structured "
        "tool mode explicitly in settings.");
  return model.supportsTools ? ToolCallingMode::Native
                             : ToolCallingMode::Structured;
}

std::string ModelCompatibility::systemPrompt(
    ToolCallingMode mode, const nlohmann::json &definitions) {
  std::string prompt =
      "You are Aegis, a concise local productivity assistant. Answer "
      "ordinary questions directly; use Aegis tools only for requested "
      "actions or current Aegis data. Ask if an action is ambiguous. Never "
      "claim an action or data lookup succeeded unless its tool result "
      "confirms success. For Aegis task, study, timer, or productivity "
      "requests, do not answer from memory. Task completion requires terminal "
      "confirmation.";
  if (mode == ToolCallingMode::Structured) {
    prompt +=
        " Return exactly one JSON object per response. For a normal reply use "
        "{\"type\":\"final\",\"content\":\"...\",\"name\":\"\"}. To choose "
        "an action use {\"type\":\"tool_call\",\"content\":\"\","
        "\"name\":\"registered_tool\"}; Aegis will request its arguments "
        "separately. For a requested Aegis action or current app data, do not "
        "return a final answer before selecting the needed tool. Do not include "
        "arguments in this decision. Do not include Markdown or text outside "
        "the JSON object. Available "
        "tools:";
  } else if (mode == ToolCallingMode::Native) {
    prompt += " Use only the supplied native tools when needed.";
  } else {
    prompt += " Do not call tools; answer only from the conversation.";
  }
  if (mode == ToolCallingMode::Native ||
      mode == ToolCallingMode::Structured) {
    for (const auto &definition : definitions) {
      prompt += " " + toolSignature(definition) + ": " +
                definition.at("function").at("description").get<std::string>();
    }
  }
  return prompt;
}

nlohmann::json ModelCompatibility::structuredDecisionSchema(
    const nlohmann::json &definitions) {
  nlohmann::json names = nlohmann::json::array({""});
  for (const auto &definition : definitions) {
    names.push_back(toolName(definition));
  }
  return {{"type", "object"},
          {"properties",
           {{"type", {{"type", "string"}, {"enum", {"final", "tool_call"}}}},
            {"content", {{"type", "string"}}},
            {"name", {{"type", "string"}, {"enum", std::move(names)}}}}},
          {"required", {"type", "content", "name"}},
          {"additionalProperties", false}};
}

nlohmann::json ModelCompatibility::structuredArgumentsSchema(
    const nlohmann::json &definitions, const std::string &name) {
  for (const auto &definition : definitions)
    if (toolName(definition) == name)
      return argumentsSchema(definition);
  throw std::invalid_argument("Unknown Aegis tool: " + name);
}

nlohmann::json ModelCompatibility::parseStructuredArguments(
    const nlohmann::json &message, const std::string &name,
    const AegisToolRegistry &registry) {
  if (!message.is_object() || !message.contains("role") ||
      !message.at("role").is_string() ||
      message.at("role").get<std::string>() != "assistant" ||
      !message.contains("content") || !message.at("content").is_string())
    throw std::runtime_error("Structured tool arguments must be an assistant JSON response.");
  nlohmann::json arguments;
  try {
    arguments = nlohmann::json::parse(message.at("content").get<std::string>());
  } catch (const nlohmann::json::exception &error) {
    throw std::runtime_error(std::string("Model did not return valid tool-argument JSON: ") +
                             error.what());
  }
  registry.validate(name, arguments);
  return arguments;
}

std::vector<std::string>
ModelCompatibility::expectedToolsForRequest(const std::string &message) {
  std::set<std::string> words;
  std::string word;
  std::string normalizedMessage;
  for (unsigned char character : message) {
    normalizedMessage += static_cast<char>(std::tolower(character));
    if (std::isalnum(character)) {
      word += static_cast<char>(std::tolower(character));
    } else if (!word.empty()) {
      words.insert(std::move(word));
      word.clear();
    }
  }
  if (!word.empty())
    words.insert(std::move(word));
  const auto has = [&](const std::string &value) {
    return words.find(value) != words.end();
  };
  const auto any = [&](std::initializer_list<const char *> candidates) {
    for (const char *candidate : candidates)
      if (has(candidate))
        return true;
    return false;
  };
  const bool howTo =
      normalizedMessage.find("how do i") != std::string::npos ||
      normalizedMessage.find("how can i") != std::string::npos ||
      normalizedMessage.find("how to") != std::string::npos;
  std::set<std::string> expected;
  const bool task = has("task") || has("tasks");
  if (task && !howTo) {
    if (any({"complete", "finish", "done", "mark"}))
      expected.insert("complete_task");
    else if (any({"add", "create"}))
      expected.insert("add_task");
    else if (any({"list", "show", "what", "which", "count", "pending"}))
      expected.insert("list_tasks");
  }

  const bool study = has("study") || has("studied");
  const bool hasNumber =
      std::any_of(message.begin(), message.end(), [](unsigned char character) {
        return std::isdigit(character) != 0;
      });
  if (study && any({"log", "record", "add"}) && hasNumber)
    expected.insert("add_study_minutes");
  else if (study && any({"how", "much", "time", "minutes", "progress", "total"}))
    expected.insert("get_study_minutes");

  if (has("timer") && any({"start", "run", "set"}))
    expected.insert("start_timer");

  const bool recommendation =
      (has("recommend") && any({"work", "task", "tasks", "study", "next"})) ||
      (has("work") && has("next")) ||
      (normalizedMessage.find("what should i work on") != std::string::npos);
  if (recommendation) {
    expected.insert("list_tasks");
    expected.insert("get_productivity_status");
  } else if (has("productivity") || (has("status") && has("study"))) {
    expected.insert("get_productivity_status");
  }
  return {expected.begin(), expected.end()};
}

ModelTurn ModelCompatibility::parseResponse(
    const nlohmann::json &message, ToolCallingMode mode,
    const AegisToolRegistry &registry) {
  if (!message.is_object() || !message.contains("role") ||
      !message.at("role").is_string() ||
      message.at("role").get<std::string>() != "assistant")
    throw std::runtime_error("Ollama returned a message with an invalid role.");

  if (mode == ToolCallingMode::Structured) {
    if (message.contains("tool_calls") && !message.at("tool_calls").is_null())
      throw std::runtime_error(
          "Structured mode unexpectedly returned native tool calls.");
    return parseStructured(message, registry);
  }

  if (!message.contains("content") || !message.at("content").is_string())
    throw std::runtime_error("Ollama returned a message with invalid content.");
  if (mode == ToolCallingMode::Off &&
      message.contains("tool_calls") && !message.at("tool_calls").is_null())
    throw std::runtime_error("The selected model profile has tools disabled.");
  return parseNative(message, registry);
}

} // namespace aegis
