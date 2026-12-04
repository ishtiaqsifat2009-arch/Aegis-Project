cmake_minimum_required(VERSION 3.16)
project(aegis LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(CURL REQUIRED)
find_package(nlohmann_json 3.2.0 REQUIRED)

add_executable(aegis
  main.cpp
  ai_assistant.cpp
  aegis_tools.cpp
  atomic_file.cpp
  conversation_history.cpp
  interrupt_state.cpp
  model_compatibility.cpp
  model_profile.cpp
  ollama_client.cpp
)

target_link_libraries(aegis PRIVATE CURL::libcurl nlohmann_json::nlohmann_json)

if(APPLE)
  target_link_libraries(aegis PRIVATE "-framework CoreFoundation" "-framework Security")
endif()

target_compile_options(aegis PRIVATE -Wall -Wextra -Wpedantic)

include(CTest)
if(BUILD_TESTING)
  add_executable(aegis_tool_registry_tests
    tests/tool_registry_tests.cpp
    aegis_tools.cpp
  )
  target_include_directories(aegis_tool_registry_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(aegis_tool_registry_tests PRIVATE nlohmann_json::nlohmann_json)
  target_compile_options(aegis_tool_registry_tests PRIVATE -Wall -Wextra -Wpedantic)
  add_test(NAME aegis_tool_registry_tests COMMAND aegis_tool_registry_tests)

  add_executable(aegis_model_support_tests
    tests/model_support_tests.cpp
    aegis_tools.cpp
    conversation_history.cpp
    model_compatibility.cpp
    model_profile.cpp
  )
  target_include_directories(aegis_model_support_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(aegis_model_support_tests PRIVATE nlohmann_json::nlohmann_json)
  target_compile_options(aegis_model_support_tests PRIVATE -Wall -Wextra -Wpedantic)
  add_test(NAME aegis_model_support_tests COMMAND aegis_model_support_tests)

  add_executable(aegis_assistant_settings_tests
    tests/assistant_settings_tests.cpp
    ai_assistant.cpp
    aegis_tools.cpp
    atomic_file.cpp
    conversation_history.cpp
    interrupt_state.cpp
    model_compatibility.cpp
    model_profile.cpp
    ollama_client.cpp
  )
  target_include_directories(aegis_assistant_settings_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(aegis_assistant_settings_tests PRIVATE CURL::libcurl nlohmann_json::nlohmann_json)
  target_compile_options(aegis_assistant_settings_tests PRIVATE -Wall -Wextra -Wpedantic)
  if(APPLE)
    target_link_libraries(aegis_assistant_settings_tests PRIVATE "-framework CoreFoundation" "-framework Security")
  endif()
  add_test(NAME aegis_assistant_settings_tests COMMAND aegis_assistant_settings_tests)

  add_executable(aegis_model_compatibility
    tests/live_model_compatibility.cpp
    ai_assistant.cpp
    aegis_tools.cpp
    atomic_file.cpp
    conversation_history.cpp
    interrupt_state.cpp
    model_compatibility.cpp
    model_profile.cpp
    ollama_client.cpp
  )
  target_include_directories(aegis_model_compatibility PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(aegis_model_compatibility PRIVATE CURL::libcurl nlohmann_json::nlohmann_json)
  target_compile_options(aegis_model_compatibility PRIVATE -Wall -Wextra -Wpedantic)
  if(APPLE)
    target_link_libraries(aegis_model_compatibility PRIVATE "-framework CoreFoundation" "-framework Security")
  endif()
endif()
