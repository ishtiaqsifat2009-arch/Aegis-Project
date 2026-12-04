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
  return {{"type", "function"},
          {"function",
           {{"name", name},
            {"description", description},
            {"parameters",
             {{"type", "object"},
              {"properties", properties},
              {"required", required},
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

} // namespace

AegisToolRegistry::AegisToolRegistry(AegisToolHost &host) {
  const nlohmann::json stringProperty = {
      {"type", "string"}, {"description", "A concise task description."}};
  tools_.emplace(
      "add_task",
      Tool{functionTool("add_task", "Add one task to the Aegis task queue.",
                        {{"description", stringProperty}}, {"description"}),
           [&host](const nlohmann::json &arguments) {
             requireObject(arguments);
             requireOnlyKeys(arguments, {"description"});
             return host.addTask(stringArgument(arguments, "description"));
           }});

  tools_.emplace(
      "list_tasks",
      Tool{functionTool("list_tasks", "List all pending Aegis tasks.", {}, {}),
           [&host](const nlohmann::json &arguments) {
             requireObject(arguments);
             requireOnlyKeys(arguments, {});
             return host.listTasks();
           }});

  tools_.emplace(
      "complete_task",
      Tool{functionTool("complete_task", "Mark a pending task as complete.",
                        {{"id", {{"type", "integer"},
                                 {"description", "The task ID to complete."}}}},
                        {"id"}),
           [&host](const nlohmann::json &arguments) {
             requireObject(arguments);
             requireOnlyKeys(arguments, {"id"});
             return host.completeTask(integerArgument(arguments, "id"));
           }});

  tools_.emplace(
      "get_study_minutes",
      Tool{functionTool("get_study_minutes",
                        "Get the total number of study minutes recorded.",
                        {}, {}),
           [&host](const nlohmann::json &arguments) {
             requireObject(arguments);
             requireOnlyKeys(arguments, {});
             return host.getStudyMinutes();
           }});

  tools_.emplace(
      "add_study_minutes",
      Tool{functionTool(
               "add_study_minutes",
               "Log a positive number of additional study minutes.",
               {{"minutes",
                 {{"type", "integer"},
                  {"description", "The additional study minutes to record."}}}},
               {"minutes"}),
           [&host](const nlohmann::json &arguments) {
             requireObject(arguments);
             requireOnlyKeys(arguments, {"minutes"});
             return host.addStudyMinutes(integerArgument(arguments, "minutes"));
           }});

  tools_.emplace(
      "start_timer",
      Tool{functionTool("start_timer",
                        "Start Aegis's visible countdown timer. Duration must be "
                        "provided in seconds (at most 24 hours).",
                        {{"duration_seconds",
                          {{"type", "integer"},
                           {"description", "Timer length in whole seconds."}}}},
                        {"duration_seconds"}),
           [&host](const nlohmann::json &arguments) {
             requireObject(arguments);
             requireOnlyKeys(arguments, {"duration_seconds"});
             const int seconds = integerArgument(arguments, "duration_seconds");
             if (seconds < 1 || seconds > 86400)
               throw std::invalid_argument(
                   "Timer duration must be between 1 second and 24 hours.");
             return host.startTimer(seconds);
           }});

  tools_.emplace(
      "get_productivity_status",
      Tool{functionTool("get_productivity_status",
                        "Get study progress and task completion statistics.",
                        {}, {}),
           [&host](const nlohmann::json &arguments) {
             requireObject(arguments);
             requireOnlyKeys(arguments, {});
             return host.productivityStatus();
           }});
}

nlohmann::json AegisToolRegistry::definitions() const {
  nlohmann::json result = nlohmann::json::array();
  for (const auto &entry : tools_)
    result.push_back(entry.second.definition);
  return result;
}

nlohmann::json AegisToolRegistry::execute(
    const std::string &name, const nlohmann::json &arguments) const {
  const auto it = tools_.find(name);
  if (it == tools_.end())
    throw std::invalid_argument("Unknown Aegis tool: " + name);
  return it->second.handler(arguments);
}

} // namespace aegis
