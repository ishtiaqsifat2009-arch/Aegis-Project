#include "aegis_tools.h"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {

class MockHost : public aegis::AegisToolHost {
public:
  int mutationCalls = 0;

  nlohmann::json addTask(const std::string &) override {
    ++mutationCalls;
    return {{"success", true}};
  }
  nlohmann::json listTasks() const override { return {{"success", true}}; }
  nlohmann::json completeTask(int) override {
    ++mutationCalls;
    return {{"success", true}};
  }
  nlohmann::json getStudyMinutes() const override {
    return {{"success", true}};
  }
  nlohmann::json addStudyMinutes(int) override {
    ++mutationCalls;
    return {{"success", true}};
  }
  nlohmann::json startTimer(int) override {
    ++mutationCalls;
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

} // namespace

int main() {
  try {
    MockHost host;
    aegis::AegisToolRegistry registry(host);

    const auto definitions = registry.definitions();
    require(definitions.size() == 7, "Unexpected number of registered tools.");
    requireRejected(
        [&] { registry.execute("run_shell", nlohmann::json::object()); },
        "An unregistered tool was accepted.");

    requireRejected(
        [&] {
          registry.execute(
              "complete_task",
              nlohmann::json::parse(R"({"id":4294967297})"));
        },
        "An overflowing task ID was accepted.");
    requireRejected(
        [&] {
          registry.execute(
              "add_study_minutes",
              nlohmann::json::parse(R"({"minutes":2147483648})"));
        },
        "An overflowing study duration was accepted.");
    requireRejected(
        [&] {
          registry.execute(
              "complete_task",
              nlohmann::json::parse(R"({"id":1,"extra":true})"));
        },
        "An unexpected tool argument was accepted.");
    require(host.mutationCalls == 0,
            "Rejected tool arguments reached the application host.");

    const auto result =
        registry.execute("complete_task", nlohmann::json{{"id", 1}});
    require(result.value("success", false) && host.mutationCalls == 1,
            "A valid registered tool was not executed.");
    std::cout << "Tool registry validation passed.\n";
  } catch (const std::exception &error) {
    std::cerr << "Tool registry test failed: " << error.what() << '\n';
    return 1;
  }
}
