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
endif()
