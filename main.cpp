#include "ai_assistant.h"
#include "atomic_file.h"
#include "interrupt_state.h"

#include <algorithm>
#include <cerrno>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstring>
#include <cmath>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <termios.h>
#include <unistd.h>

using namespace std;

// Terminal control and color
namespace Term {
const string ACCENT = "\033[38;2;137;180;250m";  // Blue/Cyan
const string TEXT = "\033[38;2;205;214;244m";    // Soft White
const string DIM = "\033[38;2;108;112;134m";     // Overlay Gray
const string SUCCESS = "\033[38;2;166;227;161m"; // Green
const string ALERT = "\033[38;2;243;139;168m";   // Red
const string WARN = "\033[38;2;249;226;175m";    // Yellow
const string PURPLE = "\033[38;2;203;166;247m";
const string RESET = "\033[0m";
const string BOLD = "\033[1m";

void clear() { cout << "\033[2J\033[1;1H"; }
void hideCursor() { cout << "\033[?25l"; }
void showCursor() { cout << "\033[?25h"; }
void altScreen() { cout << "\033[?1049h"; }
void mainScreen() { cout << "\033[?1049l"; }
} // namespace Term

class TimerTerminalMode {
public:
  TimerTerminalMode() {
    if (!isatty(STDIN_FILENO))
      return;
    if (tcgetattr(STDIN_FILENO, &originalSettings_) < 0)
      throw system_error(errno, generic_category(),
                         "Unable to read terminal settings");
    originalFlags_ = fcntl(STDIN_FILENO, F_GETFL, 0);
    if (originalFlags_ < 0)
      throw system_error(errno, generic_category(),
                         "Unable to read terminal flags");

    termios timerSettings = originalSettings_;
    timerSettings.c_lflag &= ~(ICANON | ECHO);
    if (tcsetattr(STDIN_FILENO, TCSANOW, &timerSettings) < 0)
      throw system_error(errno, generic_category(),
                         "Unable to configure timer input");
    settingsChanged_ = true;
    if (fcntl(STDIN_FILENO, F_SETFL, originalFlags_ | O_NONBLOCK) < 0) {
      const int error = errno;
      tcsetattr(STDIN_FILENO, TCSANOW, &originalSettings_);
      settingsChanged_ = false;
      throw system_error(error, generic_category(),
                         "Unable to configure nonblocking timer input");
    }
    flagsChanged_ = true;
    Term::hideCursor();
  }

  ~TimerTerminalMode() {
    if (flagsChanged_ && fcntl(STDIN_FILENO, F_SETFL, originalFlags_) < 0)
      cerr << "Unable to restore terminal flags: " << strerror(errno) << "\n";
    if (settingsChanged_ &&
        tcsetattr(STDIN_FILENO, TCSANOW, &originalSettings_) < 0)
      cerr << "Unable to restore terminal settings: " << strerror(errno) << "\n";
    Term::showCursor();
  }

  bool readKey(char &key) const {
    if (!flagsChanged_)
      return false;
    const ssize_t count = read(STDIN_FILENO, &key, 1);
    if (count > 0)
      return true;
    if (count == 0 || errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
      return false;
    throw system_error(errno, generic_category(), "Unable to read timer input");
  }

private:
  termios originalSettings_{};
  int originalFlags_ = -1;
  bool settingsChanged_ = false;
  bool flagsChanged_ = false;
};

// data struct
struct Task {
  int id;
  string description;
  bool completed;

  string serialize() const {
    return to_string(id) + "|" + to_string(completed) + "|" + description;
  }

  static Task deserialize(const string &data) {
    Task t{};
    size_t p1 = data.find('|');
    if (p1 == string::npos)
      throw invalid_argument("Task record is missing required fields.");
    size_t p2 = data.find('|', p1 + 1);
    if (p2 == string::npos)
      throw invalid_argument("Task record is missing required fields.");

    size_t parsedId = 0;
    size_t parsedCompleted = 0;
    const string idText = data.substr(0, p1);
    const string completedText = data.substr(p1 + 1, p2 - p1 - 1);
    t.id = stoi(idText, &parsedId);
    const int completed = stoi(completedText, &parsedCompleted);
    if (parsedId != idText.size() || parsedCompleted != completedText.size() ||
        t.id < 1 || (completed != 0 && completed != 1))
      throw invalid_argument("Task record contains invalid values.");
    t.completed = completed == 1;
    t.description = data.substr(p2 + 1);
    return t;
  }
};

// Engine
class AegisEngine : public aegis::AegisToolHost {
private:
  int studyMinutes = 0;
  const int GOAL = 180;
  vector<Task> tasks;
  vector<string> preservedTaskRecords;
  int nextTaskId = 1;
  string lastLog = "Aesthetics online. AI module idling.";
  bool running = true;
  bool persistenceLoadFailed = false;

  map<string, function<void(const vector<string> &)>> dispatcher;

  // uiFormatting
  string pad(const string &s, size_t width) {
    if (s.length() >= width)
      return s.substr(0, width - 3) + "...";
    return s + string(width - s.length(), ' ');
  }

  string progressBar(float percentage, int width = 30) {
    int filled = static_cast<int>(percentage * width);
    string bar = Term::ACCENT;
    for (int i = 0; i < width; i++)
      bar += (i < filled ? "━" : "╍");
    return bar + Term::RESET;
  }

  string formatTimeStr(int totalSeconds) {
    int h = totalSeconds / 3600;
    int m = (totalSeconds % 3600) / 60;
    int s = totalSeconds % 60;
    stringstream ss;
    if (h > 0)
      ss << setw(2) << setfill('0') << h << ":";
    ss << setw(2) << setfill('0') << m << ":" << setw(2) << setfill('0') << s;
    return ss.str();
  }

  // Clock Font generator
  vector<string> getBigChar(char c) {
    switch (c) {
    case '0':
      return {"███", "█ █", "█ █", "█ █", "███"};
    case '1':
      return {" ██", "  █", "  █", "  █", "███"};
    case '2':
      return {"███", "  █", "███", "█  ", "███"};
    case '3':
      return {"███", "  █", "███", "  █", "███"};
    case '4':
      return {"█ █", "█ █", "███", "  █", "  █"};
    case '5':
      return {"███", "█  ", "███", "  █", "███"};
    case '6':
      return {"███", "█  ", "███", "█ █", "███"};
    case '7':
      return {"███", "  █", "  █", "  █", "  █"};
    case '8':
      return {"███", "█ █", "███", "█ █", "███"};
    case '9':
      return {"███", "█ █", "███", "  █", "███"};
    case ':':
      return {"   ", " ▄ ", "   ", " ▀ ", "   "};
    default:
      return {"   ", "   ", "   ", "   ", "   "};
    }
  }

  void printBigClock(const string &timeStr) {
    vector<vector<string>> chars;
    for (char c : timeStr)
      chars.push_back(getBigChar(c));

    for (int row = 0; row < 5; row++) {
      cout << "\t\t";
      for (size_t i = 0; i < chars.size(); i++)
        cout << chars[i][row] << " ";
      cout << "\n";
    }
  }

  int parseDuration(const string &input) {
    if (input.empty())
      return -1;
    char unit = input.back();
    const bool hasUnit = !isdigit(static_cast<unsigned char>(unit));
    const string valStr =
        hasUnit ? input.substr(0, input.size() - 1) : input;
    long long value = 0;
    try {
      size_t parsed = 0;
      value = stoll(valStr, &parsed);
      if (parsed != valStr.size() || value <= 0)
        return -1;
    } catch (const exception &) {
      return -1;
    }

    long long multiplier = 1;
    if (hasUnit && unit == 'h')
      multiplier = 3600;
    else if (hasUnit && unit == 'm')
      multiplier = 60;
    else if (hasUnit && unit != 's')
      return -1;
    if (value > numeric_limits<int>::max() / multiplier)
      return -1;
    return static_cast<int>(value * multiplier);
  }

  void drawTimerFrame(int remaining, int total, const string &title) {
    Term::clear();
    float p = 1.0f - (static_cast<float>(remaining) / total);
    string timeStr = formatTimeStr(remaining);

    cout << "\n\n\t" << Term::DIM
         << "╭────────────────────────────────────────────────────────╮\n";
    cout << "\t│" << Term::ACCENT << Term::BOLD << " " << pad(title, 55)
         << Term::DIM << "│\n";
    cout << "\t├────────────────────────────────────────────────────────┤\n"
         << Term::RESET;

    cout << "\n\n" << Term::TEXT << Term::BOLD;
    printBigClock(timeStr);
    cout << Term::RESET << "\n\n";

    cout << "\t" << Term::DIM << "│ " << progressBar(p, 54) << Term::DIM
         << " │\n";
    cout << "\t╰────────────────────────────────────────────────────────╯\n";
    cout << Term::DIM << "\n\t   Press [" << Term::ALERT << "q" << Term::DIM
         << "] to instantly exit timer\n"
         << Term::RESET;
  }

  aegis::json markTaskComplete(int id, bool persist) {
    if (id < 1)
      return {{"success", false}, {"error", "Task ID must be positive."}};
    const auto task = find_if(tasks.begin(), tasks.end(),
                              [id](const Task &candidate) {
                                return candidate.id == id;
                              });
    if (task == tasks.end())
      return {{"success", false}, {"error", "Task ID not found."}};
    if (task->completed)
      return {{"success", false}, {"error", "Task is already complete."}};
    task->completed = true;
    const bool persisted = !persist || save();
    return {{"success", true},
            {"persisted", persisted},
            {"task", {{"id", task->id}, {"description", task->description}}},
            {"message", persisted ? "Task marked complete."
                                  : "Task marked complete in memory, but saving failed."}};
  }

  aegis::json createTaskRecord(const string &description) {
    if (description.empty())
      return {{"success", false}, {"error", "Task description cannot be empty."}};
    if (description.find_first_of("\r\n") != string::npos)
      return {{"success", false},
              {"error", "Task descriptions cannot contain line breaks."}};
    if (nextTaskId < 1 || nextTaskId == numeric_limits<int>::max())
      return {{"success", false}, {"error", "No task IDs are available."}};
    tasks.push_back({nextTaskId++, description, false});
    const bool persisted = save();
    return {{"success", true},
            {"persisted", persisted},
            {"task", {{"id", tasks.back().id},
                      {"description", tasks.back().description}}},
            {"message", persisted ? "Task added." : "Task added in memory, but saving failed."}};
  }

  aegis::json adjustStudyMinutes(int minutes) {
    const long long updated =
        static_cast<long long>(studyMinutes) + static_cast<long long>(minutes);
    if (updated < numeric_limits<int>::min() ||
        updated > numeric_limits<int>::max())
      return {{"success", false}, {"error", "Study total is too large to update."}};
    studyMinutes = static_cast<int>(updated);
    const bool persisted = save();
    return {{"success", true},
            {"persisted", persisted},
            {"study_minutes", studyMinutes},
            {"added_minutes", minutes},
            {"message", persisted ? "Study time logged."
                                  : "Study time logged in memory, but saving failed."}};
  }

public:
  AegisEngine() { setupCommands(); }
  ~AegisEngine() {
    Term::showCursor();
    Term::mainScreen();
  }

  void runAssistant(const vector<string> &args) {
    try {
      aegis::AiAssistant assistant(*this);
      cout << "\n" << Term::PURPLE << Term::BOLD
           << "  AEGIS AI  " << Term::RESET << Term::DIM << "Model: "
           << assistant.config().model
           << "  |  /exit to return  /clear to reset  /model [name] to change\n"
           << Term::RESET;
      for (const string &notice : assistant.notices())
        cout << Term::WARN << "  " << notice << Term::RESET << "\n";

      string pendingMessage;
      for (size_t i = 1; i < args.size(); ++i)
        pendingMessage += (pendingMessage.empty() ? "" : " ") + args[i];

      while (!aegis::interruptRequested) {
        string message;
        if (!pendingMessage.empty()) {
          message = pendingMessage;
          pendingMessage.clear();
          cout << Term::ACCENT << "  You: " << Term::TEXT << message
               << Term::RESET << "\n";
        } else {
          cout << Term::ACCENT << "  You: " << Term::TEXT << flush;
          if (!getline(cin, message))
            break;
        }

        if (message == "/exit" || message == "exit" || message == "quit")
          break;
        if (message == "/clear") {
          cout << Term::WARN << "  Clear saved conversation history? [y/N] "
               << Term::RESET << flush;
          string confirmation;
          if (!getline(cin, confirmation))
            break;
          if (confirmation == "y" || confirmation == "Y" ||
              confirmation == "yes" || confirmation == "YES") {
            assistant.clearConversation();
            cout << Term::SUCCESS << "  Conversation cleared.\n" << Term::RESET;
          } else {
            cout << Term::DIM << "  Conversation kept.\n" << Term::RESET;
          }
          continue;
        }
        if (message == "/model" || message.compare(0, 7, "/model ") == 0) {
          const string model = message == "/model" ? "" : message.substr(7);
          if (model.empty()) {
            cout << Term::DIM << "  Current model: " << assistant.config().model
                 << Term::RESET << "\n";
          } else {
            try {
              assistant.changeModel(model);
              cout << Term::SUCCESS << "  Model set to " << model << ".\n"
                   << Term::RESET;
            } catch (const exception &error) {
              cout << Term::ALERT << "  " << error.what() << Term::RESET << "\n";
            }
          }
          continue;
        }
        if (message.empty())
          continue;

        cout << Term::DIM << "  Aegis is thinking..." << Term::RESET << flush;
        try {
          const string response = assistant.sendMessage(
              message, [](const string &toolName) {
                cout << "\r" << string(32, ' ') << "\r" << Term::PURPLE
                     << "  ↳ Aegis tool: " << toolName << Term::RESET << "\n"
                     << Term::DIM << "  Aegis is thinking..." << Term::RESET
                     << flush;
              });
          for (const string &notice : assistant.takeNotices())
            cout << Term::WARN << "  " << notice << Term::RESET << "\n";
          cout << "\r" << string(32, ' ') << "\r" << Term::PURPLE << Term::BOLD
               << "  Aegis:" << Term::RESET << "\n";
          istringstream lines(response);
          string line;
          while (getline(lines, line))
            cout << Term::TEXT << "  │ " << line << Term::RESET << "\n";
        } catch (const exception &error) {
          for (const string &notice : assistant.takeNotices())
            cout << Term::WARN << "  " << notice << Term::RESET << "\n";
          cout << "\r" << string(32, ' ') << "\r" << Term::ALERT
               << "  AI error: " << error.what() << Term::RESET << "\n";
        }
      }
      cout << Term::DIM << "  Returning to Aegis.\n" << Term::RESET;
      lastLog = "AI conversation closed.";
    } catch (const exception &error) {
      cout << Term::ALERT << "  AI initialization failed: " << error.what()
           << Term::RESET << "\n";
      lastLog = "AI initialization failed.";
    }
  }

  void runSettings() {
    try {
      aegis::AiAssistant assistant(*this);
      for (const string &notice : assistant.takeNotices())
        cout << Term::WARN << "  " << notice << Term::RESET << "\n";

      vector<aegis::OllamaModel> models;
      string discoveryError;
      auto refreshModels = [&]() {
        try {
          models = assistant.refreshModels();
          discoveryError.clear();
        } catch (const exception &error) {
          models.clear();
          discoveryError = error.what();
        }
      };
      auto showModels = [&]() {
        const auto &config = assistant.config();
        cout << "\n" << Term::PURPLE << Term::BOLD
             << "  MODEL SETTINGS" << Term::RESET << "\n"
             << "  Active: " << Term::ACCENT << config.model << Term::RESET
             << "  |  Tool mode: " << aegis::toString(config.profile.toolMode)
             << "\n";
        const bool activeInstalled =
            find_if(models.begin(), models.end(),
                    [&](const aegis::OllamaModel &model) {
                      return model.name == config.model;
                    }) != models.end();
        if (!activeInstalled)
          cout << Term::WARN << "  Selected model is not in the current Ollama "
               << "model list; it will not be changed automatically."
               << Term::RESET << "\n";
        if (!discoveryError.empty())
          cout << Term::ALERT << "  Model discovery failed: " << discoveryError
               << Term::RESET << "\n";
        else if (models.empty())
          cout << Term::DIM << "  No installed models were reported.\n"
               << Term::RESET;
        else {
          cout << "  Installed models:\n";
          for (size_t i = 0; i < models.size(); ++i) {
            const auto &model = models[i];
            cout << "    [" << i + 1 << "] " << model.name;
            if (model.name == config.model)
              cout << Term::SUCCESS << "  (active)" << Term::RESET;
            if (!model.parameterSize.empty())
              cout << "  " << model.parameterSize;
            if (model.contextLength)
              cout << "  context " << *model.contextLength;
            cout << "  |  ";
            if (!model.capabilitiesKnown)
              cout << "tool support unknown";
            else
              cout << (model.supportsTools ? "native tools advertised"
                                           : "no native tools advertised");
            cout << "\n";
          }
        }
        cout << "  Enter a model number to select, r to refresh, p to edit "
             << "profile, q to return.\n"
             << Term::ACCENT << "  Settings> " << Term::TEXT << flush;
      };
      auto editProfile = [&]() {
        for (;;) {
          const aegis::ModelProfile &current = assistant.config().profile;
          cout << "\n" << Term::PURPLE << Term::BOLD
               << "  PROFILE FOR " << assistant.config().model << Term::RESET
               << "\n"
               << "    1. Temperature: " << current.temperature << "\n"
               << "    2. Maximum generated tokens: " << current.maxTokens << "\n"
               << "    3. Context size: " << current.contextSize << "\n"
               << "    4. Retained conversation turns: "
               << current.historyTurnLimit << "\n"
               << "    5. Tool-calling mode: "
               << aegis::toString(current.toolMode) << "\n"
               << "    6. Thinking tokens: "
               << (current.thinking ? "enabled" : "disabled") << "\n"
               << "    q. Return\n"
               << Term::ACCENT << "  Profile> " << Term::TEXT << flush;
          string choice;
          if (!getline(cin, choice) || choice == "q" || choice == "Q")
            return;
          aegis::ModelProfile updated = current;
          try {
            if (choice == "5") {
              cout << "  Mode (auto/native/structured/off): " << flush;
              string mode;
              if (!getline(cin, mode))
                return;
              updated.toolMode = aegis::toolCallingModeFromString(mode);
            } else if (choice == "6") {
              cout << "  Thinking (on/off): " << flush;
              string thinking;
              if (!getline(cin, thinking))
                return;
              if (thinking == "on" || thinking == "true")
                updated.thinking = true;
              else if (thinking == "off" || thinking == "false")
                updated.thinking = false;
              else
                throw invalid_argument("Thinking must be on or off.");
            } else {
              cout << "  New value: " << flush;
              string value;
              if (!getline(cin, value))
                return;
              size_t parsed = 0;
              if (choice == "1") {
                updated.temperature = stod(value, &parsed);
                if (parsed != value.size())
                  throw invalid_argument("Enter a numeric temperature.");
              } else {
                const int number = stoi(value, &parsed);
                if (parsed != value.size())
                  throw invalid_argument("Enter a whole number.");
                if (choice == "2")
                  updated.maxTokens = number;
                else if (choice == "3")
                  updated.contextSize = number;
                else if (choice == "4")
                  updated.historyTurnLimit = number;
                else
                  throw invalid_argument("Choose a listed profile setting.");
              }
            }
            assistant.updateProfile(updated);
            cout << Term::SUCCESS << "  Profile saved for "
                 << assistant.config().model << ".\n" << Term::RESET;
          } catch (const exception &error) {
            cout << Term::ALERT << "  " << error.what() << Term::RESET << "\n";
          }
        }
      };

      refreshModels();
      for (;;) {
        showModels();
        string command;
        if (!getline(cin, command) || command == "q" || command == "Q")
          break;
        if (command == "r" || command == "R") {
          refreshModels();
          continue;
        }
        if (command == "p" || command == "P") {
          editProfile();
          continue;
        }
        try {
          size_t parsed = 0;
          const unsigned long selection = stoul(command, &parsed);
          if (parsed != command.size() || selection < 1 ||
              selection > models.size())
            throw invalid_argument("Select a model number from the current list.");
          assistant.changeModel(models[selection - 1].name);
          cout << Term::SUCCESS << "  Active model saved as "
               << assistant.config().model << ".\n" << Term::RESET;
        } catch (const exception &error) {
          cout << Term::ALERT << "  " << error.what() << Term::RESET << "\n";
        }
      }
    } catch (const exception &error) {
      cout << Term::ALERT << "  Settings could not be opened: " << error.what()
           << Term::RESET << "\n";
    }
  }

  aegis::json addTask(const string &description) override {
    const size_t first = description.find_first_not_of(" \t\r\n");
    const size_t last = description.find_last_not_of(" \t\r\n");
    if (first == string::npos)
      return {{"success", false}, {"error", "Task description cannot be empty."}};
    const string cleaned = description.substr(first, last - first + 1);
    if (cleaned.size() > 500)
      return {{"success", false},
              {"error", "Task description cannot exceed 500 characters."}};
    return createTaskRecord(cleaned);
  }

  aegis::json listTasks() const override {
    aegis::json pending = aegis::json::array();
    for (const auto &task : tasks) {
      if (!task.completed)
        pending.push_back({{"id", task.id}, {"description", task.description}});
    }
    return {{"success", true}, {"pending_tasks", pending}};
  }

  aegis::json completeTask(int id) override {
    if (id < 1)
      return {{"success", false}, {"error", "Task ID must be positive."}};
    const auto task = find_if(tasks.begin(), tasks.end(),
                              [id](const Task &candidate) {
                                return candidate.id == id;
                              });
    if (task == tasks.end())
      return {{"success", false}, {"error", "Task ID not found."}};
    if (task->completed)
      return {{"success", false}, {"error", "Task is already complete."}};
    cout << "\n" << Term::WARN << "  Confirm completing task [" << task->id << "] "
         << task->description << "? [y/N] " << Term::RESET << flush;
    string confirmation;
    if (!getline(cin, confirmation) ||
        (confirmation != "y" && confirmation != "Y" &&
         confirmation != "yes" && confirmation != "YES"))
      return {{"success", false},
              {"cancelled", true},
              {"error", "Task completion was not confirmed."}};
    return markTaskComplete(id, true);
  }

  aegis::json getStudyMinutes() const override {
    const double progress = min(1.0, static_cast<double>(studyMinutes) / GOAL);
    return {{"success", true},
            {"study_minutes", studyMinutes},
            {"daily_goal_minutes", GOAL},
            {"goal_percent", static_cast<int>(progress * 100)}};
  }

  aegis::json addStudyMinutes(int minutes) override {
    if (minutes < 1 || minutes > 10080)
      return {{"success", false},
              {"error", "Study minutes must be between 1 and 10080."}};
    return adjustStudyMinutes(minutes);
  }

  aegis::json startTimer(int durationSeconds) override {
    if (durationSeconds < 1 || durationSeconds > 86400)
      return {{"success", false},
              {"error", "Timer duration must be between 1 second and 24 hours."}};
    runCountdown(durationSeconds, "AI STUDY TIMER");
    const bool completed = lastLog.find("completed successfully") != string::npos;
    return {{"success", completed},
            {"duration_seconds", durationSeconds},
            {"message", completed ? "Timer completed." : "Timer was cancelled."}};
  }

  aegis::json productivityStatus() const override {
    int pending = 0;
    int completed = 0;
    for (const auto &task : tasks)
      task.completed ? ++completed : ++pending;
    const double progress = min(1.0, static_cast<double>(studyMinutes) / GOAL);
    return {{"success", true},
            {"study_minutes", studyMinutes},
            {"daily_goal_minutes", GOAL},
            {"goal_percent", static_cast<int>(progress * 100)},
            {"pending_tasks", pending},
            {"completed_tasks", completed}};
  }

  void setupCommands() {
    dispatcher["exit"] = [this](const vector<string> &) { running = false; };
    dispatcher["save"] = [this](const vector<string> &) {
      lastLog = save() ? "Data state compiled and saved."
                       : Term::ALERT + "Error: Data could not be saved." + Term::RESET;
    };

    dispatcher["study"] = [this](const vector<string> &args) {
      if (args.size() > 1) {
        try {
          int added = stoi(args[1]);
          const aegis::json result = adjustStudyMinutes(added);
          lastLog = result.value("success", false)
                        ? "Logged " + to_string(added) + " minutes."
                        : Term::ALERT + result.value("error", string("Invalid study time.")) +
                              Term::RESET;
        } catch (const exception &) {
          lastLog = Term::ALERT + "Error: Requires integer." + Term::RESET;
        }
      }
    };

    dispatcher["edit"] = [this](const vector<string> &args) {
      if (args.size() == 3 && args[1] == "time") {
        try {
          studyMinutes = max(0, stoi(args[2]));
          lastLog = Term::WARN + "Time overwritten to " +
                    to_string(studyMinutes) + " min." + Term::RESET;
        } catch (...) {
          lastLog = Term::ALERT + "Error: Requires integer." + Term::RESET;
        }
      } else {
        lastLog = "Usage: edit time <minutes>";
      }
    };

    dispatcher["add"] = [this](const vector<string> &args) {
      if (args.size() > 1) {
        string desc;
        for (size_t i = 1; i < args.size(); i++)
          desc += args[i] + (i == args.size() - 1 ? "" : " ");
        const aegis::json result = createTaskRecord(desc);
        lastLog = result.value("success", false)
                      ? "Task added safely."
                      : Term::ALERT +
                            result.value("error", string("Task could not be added.")) +
                            Term::RESET;
      }
    };

    dispatcher["done"] = [this](const vector<string> &args) {
      if (args.size() > 1) {
        try {
          int id = stoi(args[1]);
          const aegis::json result = markTaskComplete(id, false);
          lastLog = result.value("success", false)
                        ? Term::SUCCESS + "Task resolved." + Term::RESET
                        : Term::DIM +
                              result.value("error", string("Task could not be completed.")) +
                              Term::RESET;
        } catch (const exception &) {
          lastLog = Term::ALERT + "Error: Invalid index." + Term::RESET;
        }
      }
    };

    dispatcher["timer"] = [this](const vector<string> &args) {
      if (args.size() > 1) {
        int sec = parseDuration(args[1]);
        if (sec > 0)
          runCountdown(sec, "COUNTDOWN TIMER");
        else
          lastLog = Term::ALERT +
                    "Error: Format parsing failed. Use 30s, 20m, 1h." +
                    Term::RESET;
      }
    };

    dispatcher["ask"] = [this](const vector<string> &args) {
      runAssistant(args);
    };
    dispatcher["settings"] = [this](const vector<string> &) {
      runSettings();
    };
  }

  void load() {
    ifstream f("aegis_v9.dat");
    if (!f)
      return;
    string line;
    if (!getline(f, line)) {
      persistenceLoadFailed = true;
      cerr << Term::WARN
           << "Aegis data header is missing; the original file will not be overwritten."
           << Term::RESET << "\n";
      return;
    }
    {
      stringstream ss(line);
      int storedStudyMinutes = 0;
      int storedNextTaskId = 0;
      string extra;
      if (!(ss >> storedStudyMinutes >> storedNextTaskId) ||
          storedNextTaskId < 1 || (ss >> extra)) {
        persistenceLoadFailed = true;
        cerr << Term::WARN
             << "Aegis data header is invalid; the original file will not be overwritten."
             << Term::RESET << "\n";
      } else {
        studyMinutes = storedStudyMinutes;
        nextTaskId = storedNextTaskId;
      }
    }
    while (getline(f, line)) {
      if (line.empty())
        continue;
      try {
        tasks.push_back(Task::deserialize(line));
      } catch (const exception &error) {
        preservedTaskRecords.push_back(line);
        cerr << Term::WARN << "Skipping invalid task record while loading "
             << "(original record will be preserved): " << error.what()
             << Term::RESET << "\n";
      }
    }
    int maximumTaskId = 0;
    for (const auto &task : tasks)
      maximumTaskId = max(maximumTaskId, task.id);
    if (!persistenceLoadFailed && nextTaskId <= maximumTaskId) {
      nextTaskId = maximumTaskId == numeric_limits<int>::max()
                       ? maximumTaskId
                       : maximumTaskId + 1;
      cerr << Term::WARN
           << "Adjusted the next task ID to avoid reusing an existing ID."
           << Term::RESET << "\n";
    }
  }

  bool save() {
    if (persistenceLoadFailed) {
      cerr << Term::ALERT
           << "Aegis data was not saved because its header could not be read."
           << Term::RESET << "\n";
      return false;
    }
    ostringstream contents;
    contents << studyMinutes << " " << nextTaskId << "\n";
    for (const auto &t : tasks)
      contents << t.serialize() << "\n";
    for (const auto &record : preservedTaskRecords)
      contents << record << "\n";
    try {
      aegis::writeFileAtomically("aegis_v9.dat", contents.str());
    } catch (const exception &error) {
      cerr << Term::ALERT << "Unable to save Aegis data: " << error.what()
           << Term::RESET << "\n";
      return false;
    }
    return true;
  }

  void runCountdown(int totalSeconds, const string &title) {
    TimerTerminalMode terminalMode;

    bool aborted = false;
    auto startTime = chrono::steady_clock::now();
    int lastRemaining = totalSeconds;

    drawTimerFrame(lastRemaining, totalSeconds, title);

    while (lastRemaining > 0 && !aegis::interruptRequested) {
      char c;
      if (terminalMode.readKey(c)) {
        if (c == 'q' || c == 'Q') {
          aborted = true;
          break;
        }
      }
      this_thread::sleep_for(chrono::milliseconds(50));
      auto elapsed = chrono::duration_cast<chrono::seconds>(
                         chrono::steady_clock::now() - startTime)
                         .count();
      int remaining = totalSeconds - elapsed;

      if (remaining != lastRemaining) {
        if (remaining <= 0)
          break;
        lastRemaining = remaining;
        drawTimerFrame(lastRemaining, totalSeconds, title);
      }
    }

    if (aegis::interruptRequested)
      aborted = true;
    if (aborted)
      lastLog = Term::WARN + "Timer aborted instantly." + Term::RESET;
    else
      lastLog =
          Term::SUCCESS + title + " completed successfully." + Term::RESET;
  }

  void render() {
    Term::clear();
    float p = min(1.0f, static_cast<float>(studyMinutes) / GOAL);

    cout << "\n";
    cout
        << Term::DIM
        << "  ╭────────────────────────────────────────────────────────────╮\n";
    cout << "  │ " << Term::ACCENT << Term::BOLD << pad("AEGIS WORKSPACE", 58)
         << Term::DIM << " │\n";
    cout << "  ├────────────────────────────────────────────────────────────┤\n"
         << Term::RESET;

    string stats =
        "Logged: " + to_string(studyMinutes) + " / " + to_string(GOAL) + " min";
    cout << "  " << Term::DIM << "│ " << Term::TEXT << pad(stats, 20) << " "
         << progressBar(p, 30) << " " << Term::ACCENT << setw(4)
         << static_cast<int>(p * 100) << "% " << Term::DIM << "│\n";
    cout
        << "  ├────────────────────────────────────────────────────────────┤\n";

    cout << "  │ " << Term::ACCENT << Term::BOLD << pad("QUEUE", 58)
         << Term::DIM << " │\n";

    int displayCount = 0;
    for (const auto &t : tasks) {
      if (!t.completed) {
        string row = "  [" + to_string(t.id) + "] " + t.description;
        cout << "  │ " << Term::TEXT << pad(row, 58) << Term::DIM << " │\n";
        displayCount++;
      }
    }
    if (displayCount == 0)
      cout << "  │ " << Term::DIM << pad("  Queue clear. Rest.", 58)
           << Term::DIM << " │\n";

    cout
        << "  ├────────────────────────────────────────────────────────────┤\n";
    cout << "  │ " << Term::DIM << "LOG: " << Term::TEXT << pad(lastLog, 53)
         << Term::DIM << " │\n";
    cout
        << "  "
           "╰────────────────────────────────────────────────────────────╯\n\n";

    cout << "  " << Term::DIM
         << "Commands: study <min> | edit time <min> | add <task> \n"
         << "            done <id> | timer <val>[s/m/h] | ask | settings | exit\n\n"
         << Term::RESET;
    cout << "  " << Term::ACCENT << "╰─❯ " << Term::TEXT;
  }

  void run() {
    Term::altScreen();
    load();
    string input;
    while (running && !aegis::interruptRequested) {
      render();
      if (!getline(cin, input))
        break;

      stringstream ss(input);
      string word;
      vector<string> args;
      while (ss >> word)
        args.push_back(word);

      if (args.empty())
        continue;

      if (dispatcher.count(args[0]))
        dispatcher[args[0]](args);
      else
        lastLog = Term::ALERT + "Unknown syntax: " + args[0] + Term::RESET;
    }
    if (!save())
      cerr << Term::ALERT << "Unable to save Aegis data to aegis_v9.dat."
           << Term::RESET << "\n";
  }
};

void handleSignal(int) {
  aegis::interruptRequested = 1;
}

int main() {
  struct sigaction action {};
  action.sa_handler = handleSignal;
  sigemptyset(&action.sa_mask);
  action.sa_flags = 0;
  if (sigaction(SIGINT, &action, nullptr) < 0) {
    cerr << "Unable to configure interrupt handling: " << strerror(errno) << "\n";
    return 1;
  }
  AegisEngine engine;
  engine.run();
  return 0;
}
