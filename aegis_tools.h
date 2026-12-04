#pragma once

#include <nlohmann/json.hpp>

#include <functional>
#include <map>
#include <string>

namespace aegis {

using json = nlohmann::json;

class AegisToolHost {
public:
  virtual ~AegisToolHost() = default;
  virtual nlohmann::json addTask(const std::string &description) = 0;
  virtual nlohmann::json listTasks() const = 0;
  virtual nlohmann::json completeTask(int id) = 0;
  virtual nlohmann::json getStudyMinutes() const = 0;
  virtual nlohmann::json addStudyMinutes(int minutes) = 0;
  virtual nlohmann::json startTimer(int durationSeconds) = 0;
  virtual nlohmann::json productivityStatus() const = 0;
};

class AegisToolRegistry {
public:
  explicit AegisToolRegistry(AegisToolHost &host);

  nlohmann::json definitions() const;
  bool hasTool(const std::string &name) const;
  void validate(const std::string &name,
                const nlohmann::json &arguments) const;
  nlohmann::json execute(const std::string &name,
                         const nlohmann::json &arguments) const;

private:
  using Validator = std::function<void(const nlohmann::json &)>;
  using Handler = std::function<nlohmann::json(const nlohmann::json &)>;

  struct Tool {
    nlohmann::json definition;
    Validator validator;
    Handler handler;
  };

  std::map<std::string, Tool> tools_;
};

} // namespace aegis
