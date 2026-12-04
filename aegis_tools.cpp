#include "aegis_tools.h"

#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace aegis {
namespace {

nlohmann::json functionTool(const std::string &name,
                            const std::string &description,
                            const nlohmann::json &properties,
                            const nlohmann::json &required) {
  const nlohmann::json normalizedProperties =
      properties.is_object() ? properties : nlohmann::json::object();
  const nlohmann::json normalizedRequired =
      required.is_array() ? required : nlohmann::json::array();
  return {{"type", "function"},
          {"function",
           {{"name", name},
            {"description", description},
            {"parameters",
             {{"type", "object"},
              {"properties", normalizedProperties},
              {"required", normalizedRequired},
              {"additionalProperties", false}}}}}};
}

void requireObject(const nlohmann::json &arguments) {
  if (!arguments.is_object())
    throw std::invalid_argument("Tool arguments must be a JSON object.");
}

void requireOnlyKeys(const nlohmann::json &arguments,
                     std::initializer_list<const char *> allowed) {
  for (auto it = arguments.begin(); it != arguments.end(); ++it) {
    bool found = false;
    for (const char *key : allowed)
      found = found || it.key() == key;
    if (!found)
      throw std::invalid_argument("Unexpected tool argument: " + it.key());
  }
}

int integerArgument(const nlohmann::json &arguments, const char *name) {
  if (!arguments.contains(name) || !arguments.at(name).is_number_integer())
    throw std::invalid_argument(std::string("Argument '") + name +
                                "' must be an integer.");
  const auto &value = arguments.at(name);
  if (value.is_number_unsigned()) {
    const uint64_t number = value.get<uint64_t>();
    if (number > static_cast<uint64_t>(std::numeric_limits<int>::max()))
      throw std::invalid_argument(std::string("Argument '") + name +
                                  "' is outside the supported integer range.");
    return static_cast<int>(number);
  }

  const int64_t number = value.get<int64_t>();
  if (number < std::numeric_limits<int>::min() ||
      number > std::numeric_limits<int>::max())
    throw std::invalid_argument(std::string("Argument '") + name +
                                "' is outside the supported integer range.");
  return static_cast<int>(number);
}

std::string stringArgument(const nlohmann::json &arguments, const char *name) {
  if (!arguments.contains(name) || !arguments.at(name).is_string())
    throw std::invalid_argument(std::string("Argument '") + name +
                                "' must be a string.");
  return arguments.at(name).get<std::string>();
}

void validateNoArguments(const nlohmann::json &arguments) {
  requireObject(arguments);
  requireOnlyKeys(arguments, {});
}

} // namespace

AegisToolRegistry::AegisToolRegistry(AegisToolHost &host) {
  const nlohmann::json stringProperty = {
      {"type", "string"},
      {"description", "A concise task description."},
      {"minLength", 1},
      {"maxLength", 500}};
  tools_.emplace(
      "add_task",
      Tool{functionTool("add_task", "Add one task to the Aegis task queue.",
                        {{"description", stringProperty}}, {"description"}),
           [](const nlohmann::json &arguments) {
             requireObject(arguments);
             requireOnlyKeys(arguments, {"description"});
             const std::string description =
                 stringArgument(arguments, "description");
             if (description.empty() || description.size() > 500)
               throw std::invalid_argument(
                   "Task description must contain 1 to 500 characters.");
           },
           [&host](const nlohmann::json &arguments) {
             return host.addTask(stringArgument(arguments, "description"));
           }});

  tools_.emplace(
      "list_tasks",
      Tool{functionTool("list_tasks", "List all pending Aegis tasks.", {}, {}),
           validateNoArguments,
           [&host](const nlohmann::json &arguments) {
             (void)arguments;
             return host.listTasks();
           }});

  tools_.emplace(
      "complete_task",
      Tool{functionTool("complete_task", "Mark a pending task as complete.",
                        {{"id", {{"type", "integer"},
                                 {"minimum", 1},
                                 {"description", "The task ID to complete."}}}},
                        {"id"}),
           [](const nlohmann::json &arguments) {
                                  requireObject(arguments);
                                  requireOnlyKeys(arguments, {"id"});
                                  if (integerArgument(arguments, "id") < 1)
                                    throw std::invalid_argument("Task ID must be positive.");
           },
           [&host](const nlohmann::json &arguments) {
             return host.completeTask(integerArgument(arguments, "id"));
           }});

  tools_.emplace(
      "get_study_minutes",
      Tool{functionTool("get_study_minutes",
                        "Get the total number of study minutes recorded.",
                        {}, {}),
           validateNoArguments,
           [&host](const nlohmann::json &arguments) {
             (void)arguments;
             return host.getStudyMinutes();
           }});

  tools_.emplace(
      "add_study_minutes",
      Tool{functionTool(
               "add_study_minutes",
               "Log a positive number of additional study minutes.",
               {{"minutes",
                 {{"type", "integer"},
                  {"minimum", 1},
                  {"maximum", 10080},
                  {"description", "The additional study minutes to record."}}}},
               {"minutes"}),
           [](const nlohmann::json &arguments) {
             requireObject(arguments);
             requireOnlyKeys(arguments, {"minutes"});
             const int minutes = integerArgument(arguments, "minutes");
             if (minutes < 1 || minutes > 10080)
               throw std::invalid_argument(
                   "Study minutes must be between 1 and 10080.");
           },
           [&host](const nlohmann::json &arguments) {
             return host.addStudyMinutes(integerArgument(arguments, "minutes"));
           }});

  tools_.emplace(
      "start_timer",
      Tool{functionTool("start_timer",
                        "Start Aegis's visible countdown timer. Duration must be "
                        "provided in seconds (at most 24 hours).",
                        {{"duration_seconds",
                          {{"type", "integer"},
                           {"minimum", 1},
                           {"maximum", 86400},
                           {"description", "Timer length in whole seconds."}}}},
                        {"duration_seconds"}),
           [](const nlohmann::json &arguments) {
             requireObject(arguments);
             requireOnlyKeys(arguments, {"duration_seconds"});
             const int seconds = integerArgument(arguments, "duration_seconds");
             if (seconds < 1 || seconds > 86400)
               throw std::invalid_argument(
                   "Timer duration must be between 1 second and 24 hours.");
           },
           [&host](const nlohmann::json &arguments) {
             return host.startTimer(
                 integerArgument(arguments, "duration_seconds"));
           }});

  tools_.emplace(
      "get_productivity_status",
      Tool{functionTool("get_productivity_status",
                        "Get study progress and task completion statistics.",
                        {}, {}),
           validateNoArguments,
           [&host](const nlohmann::json &arguments) {
             (void)arguments;
             return host.productivityStatus();
           }});
}

nlohmann::json AegisToolRegistry::definitions() const {
  nlohmann::json result = nlohmann::json::array();
  for (const auto &entry : tools_)
    result.push_back(entry.second.definition);
  return result;
}

bool AegisToolRegistry::hasTool(const std::string &name) const {
  return tools_.find(name) != tools_.end();
}

nlohmann::json AegisToolRegistry::execute(
    const std::string &name, const nlohmann::json &arguments) const {
  const auto it = tools_.find(name);
  if (it == tools_.end())
    throw std::invalid_argument("Unknown Aegis tool: " + name);
  it->second.validator(arguments);
  return it->second.handler(arguments);
}

void AegisToolRegistry::validate(const std::string &name,
                                 const nlohmann::json &arguments) const {
  const auto it = tools_.find(name);
  if (it == tools_.end())
    throw std::invalid_argument("Unknown Aegis tool: " + name);
  it->second.validator(arguments);
}

} // namespace aegis
