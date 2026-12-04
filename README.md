# Aegis

Aegis is a C++17 terminal productivity application for managing a task queue,
tracking study time, and running countdown timers. Its optional AI assistant
uses a locally running Ollama model to answer questions and operate those
existing features through a small, validated set of tools.

AI inference and chat history stay local. Aegis sends chat requests only to an
Ollama endpoint on the machine's loopback interface; it does not use a cloud
AI service or require an API key.

## Features

- Colorized terminal dashboard with a pending-task queue and a 180-minute
  study-goal progress indicator.
- Persistent task and study data in the existing `aegis_v9.dat` format.
- Study-time adjustment, task completion, and countdown timers with `s`, `m`,
  or `h` duration suffixes. Press `q` during a timer to cancel it.
- Interactive, multi-turn `ask` conversation with readable multiline replies,
  conversation history, `/clear`, `/model`, and `/exit` controls.
- Ollama tool calling for task management, study tracking, timers, and
  productivity status. Task completion requested by the assistant requires
  confirmation in the terminal.
- Graceful handling of Ollama connection, model, HTTP, and response-format
  errors. Aegis's non-AI commands remain available when Ollama is offline.

## Architecture

| Component | Responsibility |
| --- | --- |
| `main.cpp` | Terminal interface, `AegisEngine`, existing command dispatcher, task/study state, persistence, and countdown timer. |
| `ai_assistant.h/.cpp` | Interactive chat orchestration, system prompt, conversation/configuration loading, history validation, and tool-call round trips. |
| `ollama_client.h/.cpp` | Local HTTP requests to Ollama's `/api/chat` endpoint, JSON encoding/decoding, request timeouts, and response checks. |
| `aegis_tools.h/.cpp` | Explicit tool registry, JSON schemas, argument validation, and the narrow `AegisToolHost` interface implemented by `AegisEngine`. |
| `atomic_file.h/.cpp` | Same-directory atomic writes for Aegis data, configuration, and conversation history. New files are created with owner-only permissions. |
| `interrupt_state.h` | Shared SIGINT state used to cancel an active request or timer and let normal cleanup run. |
| `tests/tool_registry_tests.cpp` | Focused tests for the allow-listed tool registry and invalid arguments. |

The model cannot execute commands or access arbitrary files. It can only ask
for functions defined by the registry. Aegis validates each function name and
its arguments, invokes the corresponding application method, and sends the
result back to Ollama before displaying the final reply.

## Assistant tools

| Tool | Effect |
| --- | --- |
| `add_task(description)` | Add a non-empty task (up to 500 characters) to the queue. |
| `list_tasks()` | Return pending tasks and their IDs. |
| `complete_task(id)` | Mark a pending task complete after terminal confirmation. |
| `get_study_minutes()` | Read the total study minutes and daily-goal progress. |
| `add_study_minutes(minutes)` | Add 1–10,080 study minutes. |
| `start_timer(duration_seconds)` | Run the visible timer for 1 second to 24 hours. |
| `get_productivity_status()` | Read study-goal progress and pending/completed task counts. |

Tool arguments must have the expected JSON types and no unexpected fields.
Integer ranges are checked before values are passed to Aegis.

## Project layout

```text
Aegis/
├── CMakeLists.txt
├── README.md
├── main.cpp
├── ai_assistant.h / ai_assistant.cpp
├── aegis_tools.h / aegis_tools.cpp
├── ollama_client.h / ollama_client.cpp
├── atomic_file.h / atomic_file.cpp
├── interrupt_state.h
├── tests/
│   └── tool_registry_tests.cpp
└── .vscode/
    └── tasks.json
```

Runtime state and configuration are created in the application's **current
working directory**, not beside the executable:

- `aegis_v9.dat` — Aegis task and study data, retaining the existing format.
- `aegis_ai_config.json` — optional Ollama and generation settings.
- `aegis_ai_history.json` — local assistant conversation history.

These local files, generated binaries, and build directories are excluded by
`.gitignore`.

## Prerequisites

- A C++17 compiler.
- CMake 3.16 or later.
- libcurl development files.
- `nlohmann/json` CMake package (version 3.2 or later).
- Ollama installed and running locally for AI features.
- A locally available Ollama model that supports tool calling. The default is
  `gpt-oss:20b`; it may require substantial memory and disk space.

### macOS

Install the Xcode Command Line Tools if they are not already available, then
install CMake and the JSON package:

```sh
xcode-select --install
brew install cmake nlohmann-json
```

The build uses macOS's system libcurl. Install Ollama separately using the
official Ollama installer.

### Debian/Ubuntu

Install the compiler and development packages:

```sh
sudo apt update
sudo apt install build-essential cmake libcurl4-openssl-dev nlohmann-json3-dev
```

Install Ollama separately using the official Ollama installation instructions.

## Build and test

From the repository root:

```sh
cmake -S . -B build
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

The executable is `build/aegis`. These commands also work from a fresh clone;
CMake discovers libcurl and `nlohmann_json` through their installed CMake
packages. In VS Code, the default build task configures and builds with CMake.

## Configure and run

Start Ollama and download the default model:

```sh
ollama serve
ollama pull gpt-oss:20b
```

If Ollama is already running as a service or desktop application, only the
model pull may be needed. Then run Aegis from the directory where you want its
local data files to live:

```sh
./build/aegis
```

The default model is `gpt-oss:20b` at `http://127.0.0.1:11434`. No environment
variables or API credentials are required. Type `ask` to open the assistant,
or `ask <initial question>` to begin with a prompt.

### Ollama configuration

The optional `aegis_ai_config.json` file is read from the current working
directory. If it is absent or invalid, Aegis uses these defaults:

```json
{
  "endpoint": "http://127.0.0.1:11434",
  "model": "gpt-oss:20b",
  "temperature": 0.4,
  "max_tokens": 2048,
  "timeout_seconds": 120
}
```

The endpoint must be local loopback HTTP (`127.0.0.1` or `::1`); requests
bypass configured HTTP proxies. The endpoint may use a custom loopback port.
`temperature` must be between 0 and 2, `max_tokens` between 1 and 32,768, and
`timeout_seconds` between 1 and 3,600. Changing the model inside the assistant
with `/model <name>` saves the selected model to this configuration file.

## Usage examples

### Main Aegis commands

```text
study 25
add Review chapter 4
done 1
timer 30m
save
exit
```

Available commands are printed at the dashboard. Timer values accept seconds,
minutes, or hours, for example `45s`, `20m`, or `1h`.

### AI conversation

```text
ask
You: Add calculus revision to my tasks.
Aegis: Added “Calculus revision” to your task queue.
You: How much have I studied?
Aegis: You have recorded 25 minutes toward your 180-minute goal.
You: /exit
```

The exact wording depends on the selected local model. The assistant supports
`/exit` to return to Aegis, `/clear` to clear saved conversation history after
confirmation, and `/model <name>` to select a different local model. Use
`/model` without a name to show the current model.

## Limitations and future work

- Requests are synchronous and non-streaming. A request can occupy the
  assistant until it completes or reaches its configured timeout.
- Timers run synchronously in the terminal; the assistant is unavailable
  during the countdown, although `q` cancels it.
- Conversation history is retained without automatic trimming or summarizing,
  so long conversations can eventually exceed a model's context window.
- Atomic writes prevent partial files, but concurrent Aegis processes are not
  locked; the last writer can overwrite newer state from another instance.
- The terminal implementation uses POSIX terminal APIs and is intended for
  macOS/Linux, not native Windows.
- Automated CTest coverage currently focuses on tool-registry validation;
  running Ollama/model integration checks requires a local Ollama service and
  a compatible model.

Possible future work includes bounded/summarized chat context, cross-process
state locking, broader mock-HTTP tests, and a portability layer for terminal
input.
