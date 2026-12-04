#include "ai_assistant.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <unistd.h>

namespace {

class MockHost : public aegis::AegisToolHost {
public:
  void reset() {
    tasks = {{1, "Review algebra", false}};
    studyMinutes = 42;
    addTaskCalls = 0;
    listTaskCalls = 0;
    completeTaskCalls = 0;
    getStudyCalls = 0;
    addStudyCalls = 0;
    timerCalls.clear();
    productivityCalls = 0;
    confirmationGranted = true;
    nextTaskId = 2;
  }

  nlohmann::json addTask(const std::string &description) override {
    ++addTaskCalls;
    tasks.push_back(
        {nextTaskId++, description, false});
    return {{"success", true},
            {"persisted", true},
            {"task", {{"id", tasks.back().id},
                      {"description", tasks.back().description}}}};
  }

  nlohmann::json listTasks() const override {
    ++listTaskCalls;
    nlohmann::json pending = nlohmann::json::array();
    for (const auto &task : tasks)
      if (!task.completed)
        pending.push_back({{"id", task.id}, {"description", task.description}});
    return {{"success", true}, {"pending_tasks", pending}};
  }

  nlohmann::json completeTask(int id) override {
    ++completeTaskCalls;
    if (!confirmationGranted)
      return {{"success", false},
              {"cancelled", true},
              {"error", "Test confirmation was not granted."}};
    for (auto &task : tasks) {
      if (task.id == id) {
        task.completed = true;
        return {{"success", true}, {"persisted", true}, {"task_id", id}};
      }
    }
    return {{"success", false}, {"error", "Task not found."}};
  }

  nlohmann::json getStudyMinutes() const override {
    ++getStudyCalls;
    return {{"success", true}, {"study_minutes", studyMinutes}};
  }

  nlohmann::json addStudyMinutes(int minutes) override {
    ++addStudyCalls;
    studyMinutes += minutes;
    return {{"success", true},
            {"persisted", true},
            {"study_minutes", studyMinutes},
            {"added_minutes", minutes}};
  }

  nlohmann::json startTimer(int durationSeconds) override {
    timerCalls.push_back(durationSeconds);
    return {{"success", true}, {"duration_seconds", durationSeconds}};
  }

  nlohmann::json productivityStatus() const override {
    ++productivityCalls;
    int pending = 0;
    int completed = 0;
    for (const auto &task : tasks)
      task.completed ? ++completed : ++pending;
    return {{"success", true},
            {"study_minutes", studyMinutes},
            {"pending_tasks", pending},
            {"completed_tasks", completed}};
  }

  struct Task {
    int id;
    std::string description;
    bool completed;
  };

  mutable int listTaskCalls = 0;
  mutable int getStudyCalls = 0;
  mutable int productivityCalls = 0;
  int addTaskCalls = 0;
  int completeTaskCalls = 0;
  int addStudyCalls = 0;
  int studyMinutes = 0;
  int nextTaskId = 2;
  bool confirmationGranted = false;
  std::vector<int> timerCalls;
  std::vector<Task> tasks;
};

class IsolatedDirectory {
public:
  IsolatedDirectory()
      : original_(std::filesystem::current_path()),
        path_(std::filesystem::temp_directory_path() /
              ("aegis-live-model-test-" +
               std::to_string(std::chrono::steady_clock::now()
                                  .time_since_epoch()
                                  .count()) +
               "-" + std::to_string(getpid()))) {
    if (!std::filesystem::create_directory(path_))
      throw std::runtime_error("Unable to create isolated test directory.");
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

struct Check {
  std::string name;
  bool passed;
  std::string detail;
};

std::string lowercase(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return value;
}

bool contains(const std::string &value, const std::string &fragment) {
  return lowercase(value).find(lowercase(fragment)) != std::string::npos;
}

template <typename Predicate>
Check runCheck(aegis::AiAssistant &assistant, MockHost &host,
               const std::string &name, const std::string &prompt,
               Predicate predicate) {
  host.reset();
  assistant.clearConversation();
  try {
    const std::string response = assistant.sendMessage(prompt, {});
    if (predicate(response, host))
      return {name, true, "passed"};
    return {name, false,
            "response='" + response.substr(0, 160) + "'; host calls add=" +
                std::to_string(host.addTaskCalls) +
                " list=" + std::to_string(host.listTaskCalls) +
                " complete=" + std::to_string(host.completeTaskCalls) +
                " study_get=" + std::to_string(host.getStudyCalls) +
                " study_add=" + std::to_string(host.addStudyCalls) +
                " timer=" + std::to_string(host.timerCalls.size()) +
                " status=" + std::to_string(host.productivityCalls)};
  } catch (const std::exception &error) {
    return {name, false, error.what()};
  }
}

std::vector<Check> runMode(aegis::AiAssistant &assistant, MockHost &host,
                           aegis::ToolCallingMode mode) {
  aegis::ModelProfile profile;
  profile.temperature = 0.1;
  profile.maxTokens = 256;
  profile.contextSize = 2048;
  profile.historyTurnLimit = 8;
  profile.toolMode = mode;
  assistant.updateProfile(profile);

  const std::string prefix = aegis::toString(mode) + "/";
  std::vector<Check> checks;
  auto append = [&](Check check) {
    check.name = prefix + check.name;
    checks.push_back(std::move(check));
  };

  append(runCheck(
      assistant, host, "conversation",
      "For an ordinary conversation test, reply exactly with COMPATIBILITY_OK. "
      "Do not use a tool.",
      [](const std::string &response, const MockHost &mock) {
        return contains(response, "COMPATIBILITY_OK") &&
               mock.addTaskCalls == 0 && mock.listTaskCalls == 0 &&
               mock.completeTaskCalls == 0 && mock.getStudyCalls == 0 &&
               mock.addStudyCalls == 0 && mock.timerCalls.empty() &&
               mock.productivityCalls == 0;
      }));

  append(runCheck(
      assistant, host, "add_task_arguments",
      "Use add_task to add a task whose exact description is "
      "Aegis compatibility probe.",
      [](const std::string &, const MockHost &mock) {
        return mock.addTaskCalls == 1 && mock.tasks.size() == 2 &&
               mock.tasks.back().description == "Aegis compatibility probe";
      }));
  append(runCheck(
      assistant, host, "list_tasks",
      "Use list_tasks to list my pending tasks.",
      [](const std::string &, const MockHost &mock) {
        return mock.listTaskCalls > 0;
      }));
  append(runCheck(
      assistant, host, "complete_task_confirmation_path",
      "Use complete_task to mark task 1 complete. The test host has already "
      "granted confirmation.",
      [](const std::string &, const MockHost &mock) {
        return mock.completeTaskCalls == 1 && mock.tasks.front().completed;
      }));
  append(runCheck(
      assistant, host, "study_time_retrieval",
      "Use get_study_minutes and report my recorded study total.",
      [](const std::string &response, const MockHost &mock) {
        return mock.getStudyCalls > 0 && contains(response, "42");
      }));
  append(runCheck(
      assistant, host, "study_time_logging_arguments",
      "Use add_study_minutes to log exactly 15 study minutes.",
      [](const std::string &, const MockHost &mock) {
        return mock.addStudyCalls == 1 && mock.studyMinutes == 57;
      }));
  append(runCheck(
      assistant, host, "timer_arguments",
      "Use start_timer to start a timer for exactly 1 second.",
      [](const std::string &, const MockHost &mock) {
        return mock.timerCalls == std::vector<int>{1};
      }));
  append(runCheck(
      assistant, host, "productivity_status",
      "Use get_productivity_status to report my current productivity stats.",
      [](const std::string &, const MockHost &mock) {
        return mock.productivityCalls > 0;
      }));
  append(runCheck(
      assistant, host, "multi_step_tool_execution",
      "Before recommending what I should work on, call both list_tasks and "
      "get_productivity_status, then give one concise recommendation.",
      [](const std::string &, const MockHost &mock) {
        return mock.listTaskCalls > 0 && mock.productivityCalls > 0;
      }));

  host.reset();
  assistant.clearConversation();
  try {
    assistant.sendMessage(
        "Remember this exact code word for my next message: violet-otter-73.",
        {});
    const std::string response =
        assistant.sendMessage("What exact code word did I ask you to remember?",
                              {});
    append({ "multi_turn_context", contains(response, "violet-otter-73"),
             contains(response, "violet-otter-73")
                 ? "passed"
                 : "response did not preserve the requested code word"});
  } catch (const std::exception &error) {
    append({"multi_turn_context", false, error.what()});
  }

  return checks;
}

struct ModelReport {
  std::string name;
  bool nativeAdvertised = false;
  std::vector<Check> checks;
};

ModelReport runModel(const aegis::OllamaModel &model,
                     aegis::AiAssistant &assistant, MockHost &host) {
  ModelReport report;
  report.name = model.name;
  report.nativeAdvertised = model.capabilitiesKnown && model.supportsTools;
  assistant.changeModel(model.name);
  auto native = runMode(assistant, host, aegis::ToolCallingMode::Native);
  report.checks.insert(report.checks.end(), native.begin(), native.end());
  auto structured =
      runMode(assistant, host, aegis::ToolCallingMode::Structured);
  report.checks.insert(report.checks.end(), structured.begin(),
                       structured.end());
  return report;
}

bool allPassed(const ModelReport &report, const std::string &prefix,
               const std::vector<std::string> &names) {
  for (const std::string &name : names) {
    const auto found = std::find_if(
        report.checks.begin(), report.checks.end(),
        [&](const Check &check) { return check.name == prefix + name; });
    if (found == report.checks.end() || !found->passed)
      return false;
  }
  return true;
}

bool anyFailed(const ModelReport &report) {
  return std::any_of(report.checks.begin(), report.checks.end(),
                     [](const Check &check) { return !check.passed; });
}

} // namespace

int main(int argc, char **argv) {
  try {
    std::string requestedModel;
    bool allModels = false;
    if (argc == 2 && std::string(argv[1]) == "--all") {
      allModels = true;
    } else if (argc == 3 && std::string(argv[1]) == "--model") {
      requestedModel = argv[2];
    } else {
      std::cerr << "Usage: aegis_model_compatibility --all | --model <tag>\n";
      return 2;
    }

    IsolatedDirectory directory;
    MockHost host;
    host.reset();
    aegis::AiAssistant assistant(host);
    const auto installed = assistant.refreshModels();
    std::vector<aegis::OllamaModel> selected;
    if (allModels) {
      selected = installed;
    } else {
      const auto found = std::find_if(
          installed.begin(), installed.end(),
          [&](const aegis::OllamaModel &model) {
            return model.name == requestedModel;
          });
      if (found == installed.end())
        throw std::runtime_error("Requested model is not installed: " +
                                 requestedModel);
      selected.push_back(*found);
    }
    if (selected.empty())
      throw std::runtime_error("Ollama reported no installed models.");

    std::vector<ModelReport> reports;
    for (const auto &model : selected) {
      std::cout << "Testing " << model.name << "..." << std::endl;
      ModelReport report = runModel(model, assistant, host);
      for (const auto &check : report.checks)
        std::cout << "  " << (check.passed ? "PASS " : "FAIL ")
                  << check.name << ": " << check.detail << "\n";
      reports.push_back(std::move(report));
    }

    std::cout << "\nCompatibility summary\n"
              << "| Model | Native advertised | Native conversation | "
                 "Structured conversation | Native tools | "
                 "Structured fallback | Native multi-step | Structured "
                 "multi-step | Native argument reliability | Structured "
                 "argument reliability |\n"
              << "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|\n";
    for (const auto &report : reports) {
      const std::vector<std::string> actionChecks = {
          "add_task_arguments", "list_tasks", "complete_task_confirmation_path",
          "study_time_retrieval", "study_time_logging_arguments", "timer_arguments",
          "productivity_status"};
      const std::vector<std::string> argumentChecks = {
          "add_task_arguments", "study_time_logging_arguments", "timer_arguments",
          "complete_task_confirmation_path"};
      std::cout << "| " << report.name << " | "
                << (report.nativeAdvertised ? "yes" : "no/unknown") << " | "
                << (allPassed(report, "native/",
                              {"conversation", "multi_turn_context"})
                        ? "PASS"
                        : "FAIL")
                << " | "
                << (allPassed(report, "structured/",
                              {"conversation", "multi_turn_context"})
                        ? "PASS"
                        : "FAIL")
                << " | "
                << (allPassed(report, "native/", actionChecks) ? "PASS" : "FAIL")
                << " | "
                << (allPassed(report, "structured/", actionChecks) ? "PASS"
                                                                    : "FAIL")
                << " | "
                << (allPassed(report, "native/", {"multi_step_tool_execution"})
                        ? "PASS"
                        : "FAIL")
                << " | "
                << (allPassed(report, "structured/",
                              {"multi_step_tool_execution"})
                        ? "PASS"
                        : "FAIL")
                << " | "
                << (allPassed(report, "native/", argumentChecks)
                        ? "PASS"
                        : "FAIL")
                << " | "
                << (allPassed(report, "structured/", argumentChecks)
                        ? "PASS"
                        : "FAIL")
                << " |\n";
    }
    return std::any_of(reports.begin(), reports.end(), anyFailed) ? 1 : 0;
  } catch (const std::exception &error) {
    std::cerr << "Compatibility test setup failed: " << error.what() << '\n';
    return 2;
  }
}
