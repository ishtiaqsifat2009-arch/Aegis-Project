#include "ollama_client.h"
#include "interrupt_state.h"

#include <curl/curl.h>

#include <cmath>
#include <cstdint>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>

namespace aegis {
namespace {

class CurlGlobal {
public:
  CurlGlobal() {
    const CURLcode result = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (result != CURLE_OK)
      throw std::runtime_error(std::string("libcurl initialization failed: ") +
                               curl_easy_strerror(result));
  }

  ~CurlGlobal() { curl_global_cleanup(); }
};

CurlGlobal &curlGlobal() {
  static CurlGlobal instance;
  return instance;
}

struct HttpResponse {
  std::string body;
  bool exceededLimit = false;
  bool allocationFailed = false;
};

constexpr size_t MAX_RESPONSE_BYTES = 16 * 1024 * 1024;

size_t receiveResponse(char *data, size_t size, size_t count, void *target) {
  auto &response = *static_cast<HttpResponse *>(target);
  if (size != 0 && count > static_cast<size_t>(-1) / size) {
    response.exceededLimit = true;
    return 0;
  }
  const size_t bytes = size * count;
  if (bytes > MAX_RESPONSE_BYTES - response.body.size()) {
    response.exceededLimit = true;
    return 0;
  }
  try {
    response.body.append(data, bytes);
  } catch (const std::bad_alloc &) {
    response.allocationFailed = true;
    return 0;
  }
  return bytes;
}

int reportTransferProgress(void *, curl_off_t, curl_off_t, curl_off_t,
                           curl_off_t) {
  return aegis::interruptRequested ? 1 : 0;
}

template <typename Value>
void setOption(CURL *handle, CURLoption option, Value value) {
  const CURLcode result = curl_easy_setopt(handle, option, value);
  if (result != CURLE_OK)
    throw std::runtime_error(std::string("Unable to configure Ollama HTTP request: ") +
                             curl_easy_strerror(result));
}

std::string trimTrailingSlash(std::string value) {
  while (!value.empty() && value.back() == '/')
    value.pop_back();
  return value;
}

bool isLoopbackEndpoint(const std::string &endpoint) {
  const std::string prefix = "http://";
  if (endpoint.compare(0, prefix.size(), prefix) != 0)
    return false;

  const std::string authority = endpoint.substr(prefix.size());
  const size_t slash = authority.find('/');
  const std::string hostAndPort = authority.substr(0, slash);
  const size_t colon = hostAndPort.rfind(':');
  const std::string host = colon == std::string::npos
                               ? hostAndPort
                               : hostAndPort.substr(0, colon);
  const std::string port = colon == std::string::npos
                               ? "11434"
                               : hostAndPort.substr(colon + 1);
  if (host != "127.0.0.1" && host != "[::1]")
    return false;
  if (port.empty())
    return false;
  try {
    size_t parsed = 0;
    const unsigned long value = std::stoul(port, &parsed);
    return parsed == port.size() && value >= 1 && value <= 65535;
  } catch (const std::exception &) {
    return false;
  }
}

void validateConfig(const OllamaConfig &config) {
  if (!isLoopbackEndpoint(trimTrailingSlash(config.endpoint)))
    throw std::invalid_argument(
        "Ollama endpoint must use local loopback HTTP.");
  if (config.model.empty())
    throw std::invalid_argument("Ollama model name cannot be empty.");
  config.profile.validate();
  for (const auto &profile : config.profiles)
    profile.second.validate();
  if (config.timeoutSeconds < 1 || config.timeoutSeconds > 3600)
    throw std::invalid_argument("Request timeout must be between 1 and 3600 seconds.");
}

nlohmann::json getJson(const std::string &url, long timeoutSeconds) {
  (void)curlGlobal();
  CURL *rawHandle = curl_easy_init();
  if (!rawHandle)
    throw std::runtime_error("Unable to create an Ollama HTTP request.");
  const auto cleanup = [](CURL *handle) { curl_easy_cleanup(handle); };
  const std::unique_ptr<CURL, decltype(cleanup)> handle(rawHandle, cleanup);

  HttpResponse response;
  char errorBuffer[CURL_ERROR_SIZE] = {};
  setOption(handle.get(), CURLOPT_URL, url.c_str());
  setOption(handle.get(), CURLOPT_PROXY, "");
  setOption(handle.get(), CURLOPT_HTTPGET, 1L);
  setOption(handle.get(), CURLOPT_WRITEFUNCTION, receiveResponse);
  setOption(handle.get(), CURLOPT_WRITEDATA, &response);
  setOption(handle.get(), CURLOPT_ERRORBUFFER, errorBuffer);
  setOption(handle.get(), CURLOPT_CONNECTTIMEOUT, 5L);
  setOption(handle.get(), CURLOPT_TIMEOUT, timeoutSeconds);
  setOption(handle.get(), CURLOPT_NOSIGNAL, 1L);

  const CURLcode result = curl_easy_perform(handle.get());
  if (result != CURLE_OK) {
    if (aegis::interruptRequested)
      throw std::runtime_error("Ollama model discovery interrupted.");
    if (response.allocationFailed)
      throw std::runtime_error("Unable to allocate memory for Ollama model list.");
    if (response.exceededLimit)
      throw std::runtime_error("Ollama model list exceeded the 16 MiB safety limit.");
    const std::string detail =
        errorBuffer[0] == '\0' ? curl_easy_strerror(result) : errorBuffer;
    if (result == CURLE_OPERATION_TIMEDOUT)
      throw std::runtime_error("Ollama model discovery timed out: " + detail);
    throw std::runtime_error("Cannot discover local Ollama models: " + detail);
  }

  long statusCode = 0;
  const CURLcode infoResult =
      curl_easy_getinfo(handle.get(), CURLINFO_RESPONSE_CODE, &statusCode);
  if (infoResult != CURLE_OK)
    throw std::runtime_error(std::string("Unable to read Ollama HTTP status: ") +
                             curl_easy_strerror(infoResult));
  if (statusCode < 200 || statusCode >= 300) {
    std::string detail = response.body.substr(0, 512);
    if (nlohmann::json::accept(response.body)) {
      const auto errorResponse = nlohmann::json::parse(response.body);
      if (errorResponse.is_object() && errorResponse.contains("error") &&
          errorResponse.at("error").is_string())
        detail = errorResponse.at("error").get<std::string>();
    }
    throw std::runtime_error("Ollama model discovery failed (HTTP " +
                             std::to_string(statusCode) + "): " + detail);
  }
  try {
    return nlohmann::json::parse(response.body);
  } catch (const nlohmann::json::exception &error) {
    throw std::runtime_error(std::string("Ollama returned malformed model JSON: ") +
                             error.what());
  }
}

} // namespace

OllamaClient::OllamaClient(OllamaConfig config) : config_(std::move(config)) {
  validateConfig(config_);
  (void)curlGlobal();
}

const OllamaConfig &OllamaClient::config() const { return config_; }

void OllamaClient::setConfig(OllamaConfig config) {
  validateConfig(config);
  config_ = std::move(config);
}

std::vector<OllamaModel> OllamaClient::listModels() const {
  const nlohmann::json response =
      getJson(trimTrailingSlash(config_.endpoint) + "/api/tags",
              config_.timeoutSeconds);
  if (!response.is_object() || !response.contains("models") ||
      !response.at("models").is_array())
    throw std::runtime_error("Ollama model list has an invalid format.");

  std::vector<OllamaModel> models;
  for (const auto &entry : response.at("models")) {
    if (!entry.is_object() || !entry.contains("name") ||
        !entry.at("name").is_string())
      throw std::runtime_error("Ollama model list contains an invalid entry.");
    OllamaModel model;
    model.name = entry.at("name").get<std::string>();
    if (model.name.empty())
      throw std::runtime_error("Ollama returned a model with an empty name.");
    if (entry.contains("size") && entry.at("size").is_number_unsigned())
      model.size = entry.at("size").get<unsigned long long>();
    if (entry.contains("details") && entry.at("details").is_object()) {
      const auto &details = entry.at("details");
      if (details.contains("parameter_size") &&
          details.at("parameter_size").is_string())
        model.parameterSize = details.at("parameter_size").get<std::string>();
      if (details.contains("context_length") &&
          details.at("context_length").is_number_integer())
        model.contextLength = details.at("context_length").get<long>();
    }
    if (entry.contains("capabilities")) {
      if (!entry.at("capabilities").is_array())
        throw std::runtime_error(
            "Ollama returned model capabilities with an invalid format.");
      model.capabilitiesKnown = true;
      for (const auto &capability : entry.at("capabilities")) {
        if (!capability.is_string())
          throw std::runtime_error(
              "Ollama returned a non-string model capability.");
        const std::string name = capability.get<std::string>();
        model.capabilities.push_back(name);
        if (name == "tools")
          model.supportsTools = true;
      }
    }
    models.push_back(std::move(model));
  }
  return models;
}

nlohmann::json OllamaClient::chat(const nlohmann::json &messages,
                                  const nlohmann::json &tools,
                                  const nlohmann::json &format) const {
  (void)curlGlobal();
  CURL *rawHandle = curl_easy_init();
  if (!rawHandle)
    throw std::runtime_error("Unable to create an Ollama HTTP request.");
  const auto cleanup = [](CURL *handle) { curl_easy_cleanup(handle); };
  const std::unique_ptr<CURL, decltype(cleanup)> handle(rawHandle, cleanup);

  const std::string requestUrl =
      trimTrailingSlash(config_.endpoint) + "/api/chat";
  const nlohmann::json request = {
      {"model", config_.model},
      {"messages", messages},
      {"tools", tools},
      {"stream", false},
      {"think", config_.profile.thinking},
      {"options",
       {{"temperature", config_.profile.temperature},
        {"num_predict", config_.profile.maxTokens},
        {"num_ctx", config_.profile.contextSize}}}};
  nlohmann::json requestBodyJson = request;
  if (!format.is_null())
    requestBodyJson["format"] = format;
  const std::string requestBody = requestBodyJson.dump();
  HttpResponse httpResponse;
  char errorBuffer[CURL_ERROR_SIZE] = {};
  curl_slist *rawHeaders = curl_slist_append(nullptr, "Content-Type: application/json");
  if (!rawHeaders)
    throw std::runtime_error("Unable to allocate HTTP request headers.");
  const auto freeHeaders = [](curl_slist *headers) { curl_slist_free_all(headers); };
  const std::unique_ptr<curl_slist, decltype(freeHeaders)> headers(rawHeaders,
                                                                  freeHeaders);

  setOption(handle.get(), CURLOPT_URL, requestUrl.c_str());
  setOption(handle.get(), CURLOPT_HTTPHEADER, headers.get());
  setOption(handle.get(), CURLOPT_PROXY, "");
  setOption(handle.get(), CURLOPT_POST, 1L);
  setOption(handle.get(), CURLOPT_POSTFIELDS, requestBody.c_str());
  setOption(handle.get(), CURLOPT_POSTFIELDSIZE,
            static_cast<long>(requestBody.size()));
  setOption(handle.get(), CURLOPT_WRITEFUNCTION, receiveResponse);
  setOption(handle.get(), CURLOPT_WRITEDATA, &httpResponse);
  setOption(handle.get(), CURLOPT_ERRORBUFFER, errorBuffer);
  setOption(handle.get(), CURLOPT_CONNECTTIMEOUT, 5L);
  setOption(handle.get(), CURLOPT_TIMEOUT, config_.timeoutSeconds);
  setOption(handle.get(), CURLOPT_NOSIGNAL, 1L);
  setOption(handle.get(), CURLOPT_NOPROGRESS, 0L);
  setOption(handle.get(), CURLOPT_XFERINFOFUNCTION, reportTransferProgress);

  const CURLcode result = curl_easy_perform(handle.get());
  if (result != CURLE_OK) {
    if (aegis::interruptRequested)
      throw std::runtime_error("Ollama request interrupted.");
    if (httpResponse.allocationFailed)
      throw std::runtime_error("Unable to allocate memory for the Ollama response.");
    if (httpResponse.exceededLimit)
      throw std::runtime_error("Ollama response exceeded the 16 MiB safety limit.");
    const std::string detail =
        errorBuffer[0] == '\0' ? curl_easy_strerror(result) : errorBuffer;
    if (result == CURLE_OPERATION_TIMEDOUT)
      throw std::runtime_error("Ollama request timed out: " + detail);
    throw std::runtime_error(
        "Cannot reach local Ollama at " + config_.endpoint + ": " + detail +
        ". Start Ollama and try again.");
  }

  long statusCode = 0;
  const CURLcode infoResult =
      curl_easy_getinfo(handle.get(), CURLINFO_RESPONSE_CODE, &statusCode);
  if (infoResult != CURLE_OK)
    throw std::runtime_error(std::string("Unable to read Ollama HTTP status: ") +
                             curl_easy_strerror(infoResult));

  if (statusCode < 200 || statusCode >= 300) {
    std::string detail = httpResponse.body.substr(0, 512);
    if (nlohmann::json::accept(httpResponse.body)) {
      const nlohmann::json errorResponse =
          nlohmann::json::parse(httpResponse.body);
      if (errorResponse.is_object() && errorResponse.contains("error") &&
          errorResponse.at("error").is_string())
        detail = errorResponse.at("error").get<std::string>();
    }
    if (detail.empty())
      detail = "HTTP " + std::to_string(statusCode);
    if (detail.find("model") != std::string::npos &&
        (detail.find("not found") != std::string::npos ||
         detail.find("pull") != std::string::npos))
      throw std::runtime_error("Ollama model '" + config_.model +
                               "' is unavailable. Pull the model locally and retry. (" +
                               detail + ")");
    throw std::runtime_error("Ollama request failed (HTTP " +
                             std::to_string(statusCode) + "): " + detail);
  }

  nlohmann::json parsedResponse;
  try {
    parsedResponse = nlohmann::json::parse(httpResponse.body);
  } catch (const nlohmann::json::exception &error) {
    throw std::runtime_error(std::string("Ollama returned malformed JSON: ") +
                             error.what());
  }

  if (parsedResponse.contains("error")) {
    if (!parsedResponse.at("error").is_string())
      throw std::runtime_error("Ollama returned an error with an invalid format.");
    throw std::runtime_error("Ollama error: " +
                             parsedResponse.at("error").get<std::string>());
  }
  if (!parsedResponse.contains("message") ||
      !parsedResponse.at("message").is_object())
    throw std::runtime_error("Ollama response did not contain a chat message.");
  return parsedResponse;
}

} // namespace aegis
