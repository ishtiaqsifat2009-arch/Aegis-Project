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
  persistent conversation history, `/clear`, `/model`, and `/exit` controls.
- In-session `settings` menu that discovers installed Ollama models, selects
  and saves the active model, and keeps independent generation/tool profiles
  for each exact model tag.
- Ollama tool calling for task management, study tracking, timers, and
  productivity status. Task completion requested by the assistant requires
  confirmation in the terminal.
- Per-model context/history limits, generation parameters, thinking toggle,
  and native/structured/off tool modes.
- Graceful handling of Ollama connection, model, HTTP, and response-format
  errors. Aegis's non-AI commands remain available when Ollama is offline.

## Architecture

| Component | Responsibility |
| --- | --- |
| `main.cpp` | Terminal interface, `AegisEngine`, existing command dispatcher, task/study state, persistence, and countdown timer. |
| `ai_assistant.h/.cpp` | Chat orchestration, per-model configuration and persistence, context trimming, bounded tool-call loop, and tool-result round trips. |
| `ollama_client.h/.cpp` | Local HTTP requests to Ollama's `/api/chat` and `/api/tags` endpoints, JSON handling, request timeouts, model discovery, and response checks. |
| `model_compatibility.h/.cpp` | Shared internal response model, native and strict structured tool-call parsing, mode selection, and concise mode-specific prompts/schemas. |
| `model_profile.h/.cpp` | Validated per-model generation, context, history, thinking, and tool-mode settings. |
| `conversation_history.h/.cpp` | Trims old complete turns while preserving the newest retained turns and their tool/result messages. |
| `aegis_tools.h/.cpp` | Explicit tool registry, JSON schemas, argument validation, and the narrow `AegisToolHost` interface implemented by `AegisEngine`. |
| `atomic_file.h/.cpp` | Same-directory atomic writes for Aegis data, configuration, and conversation history. New files are created with owner-only permissions. |
| `interrupt_state.h/.cpp` | Shared SIGINT state used to cancel an active request or timer and let normal cleanup run. |
| `tests/` | CTest coverage for tool validation, model profiles/response parsing/history trimming, and assistant settings persistence; includes an opt-in live Ollama compatibility runner. |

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

## Model selection and compatibility

At the Aegis prompt, run `settings`. The menu queries Ollama's `/api/tags`
endpoint to list currently installed model tags, shows which model is active,
and lets you select a model without restarting. Use `r` to refresh the list,
`p` to edit the active model's profile, and `q` to return. Selection and
profiles are saved in `aegis_ai_config.json`; a model that is no longer
installed remains selected and is reported as unavailable rather than being
silently replaced.

Each model tag has an independent profile. Defaults are temperature `0.2`,
512 generated tokens, context size 4096, 12 retained conversation turns,
tool mode `auto`, and thinking disabled. The settings menu validates:

- Temperature: 0–2.
- Generated tokens: 32–8192.
- Context size: 512–131072.
- Retained turns: 0–100.
- Tool mode: `auto`, `native`, `structured`, or `off`.

`auto` uses Ollama's model metadata: native mode is selected when the model
advertises tool support; structured mode is selected if it does not. This
metadata is not a guarantee of reliable tool use. Choose `native` or
`structured` explicitly in the profile to test a specific mode. Native mode
uses Ollama tool calls. Structured mode requests one constrained JSON decision
and then arguments validated against the selected registered tool's schema.
Malformed or unrecognized outputs are rejected; structured mode is not a
reliable fallback for every model. `off` disables tools. Aegis also rejects
an unverified assistant claim when its request-intent check expects a tool
result that did not occur.

Tool execution is bounded to at most four rounds, four calls in one model
response, and eight calls in a user turn. Repeated identical calls are
rejected. Context trimming removes older complete turns according to the
active profile and retains tool-call/result pairs. Conversation history is
persisted separately from task data.

### Compatibility testing

The test binary is built when `BUILD_TESTING` is enabled. Run the compatibility
checks against all models currently reported by Ollama, or one exact tag:

```sh
./build/aegis_model_compatibility --all
./build/aegis_model_compatibility --model qwen3.5:4b
```

The runner uses an isolated temporary working directory and a mock Aegis tool
host, so it does not change the application's real tasks, study totals, or
conversation history. It reports conversational response, context, tool
arguments, confirmation path, and multi-step behavior separately for native
and structured modes. A failed check is a compatibility limitation for that
model and mode; the fact that Ollama advertises tools does not imply reliable
tool calling.

Live results from the installed tags in this environment:

| Model tag | Native conversation | Native tools | Native multi-step | Native argument reliability | Structured conversation | Structured fallback | Structured multi-step | Structured argument reliability |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| `qwen3.5:4b` | Pass | Pass | Pass | Pass | Pass | Fail | Fail | Fail |
| `gemma4:12b` | Pass | Pass | Pass | Pass | Pass | Fail | Fail | Fail |
| `gemma4:e2b` | Pass | Fail (empty `list_tasks` response) | Pass | Pass | Fail | Fail | Fail | Fail |
| `gpt-oss:20b` | Pass | Pass | Pass | Pass | Pass | Fail | Fail | Pass |

All four models advertised native tool support in Ollama's tags metadata.
Structured mode's failures included malformed/truncated JSON, invalid
decisions, and failure to select a tool. GPT-OSS produced valid structured
arguments in the argument checks but did not pass the full fallback behavior.
These are observed results for the tested Ollama/model versions and settings;
the live runner should be used again after changing models, profiles, or model
versions. Failed model responses are rejected and do not execute tools.

## Project layout

```text
Aegis/
├── CMakeLists.txt
├── README.md
├── main.cpp
├── ai_assistant.h / ai_assistant.cpp
├── aegis_tools.h / aegis_tools.cpp
├── ollama_client.h / ollama_client.cpp
├── model_compatibility.h / model_compatibility.cpp
├── model_profile.h / model_profile.cpp
├── conversation_history.h / conversation_history.cpp
├── atomic_file.h / atomic_file.cpp
├── interrupt_state.h / interrupt_state.cpp
├── tests/
│   ├── tool_registry_tests.cpp
│   ├── model_support_tests.cpp
│   ├── assistant_settings_tests.cpp
│   └── live_model_compatibility.cpp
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
- An Ollama model installed locally for AI features. The default is
  `gpt-oss:20b`; it may require substantial memory and disk space. Smaller
  models can be selected in `settings`, but their tool-call reliability varies.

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
packages. The `aegis_model_compatibility` binary is also built with testing
enabled. In VS Code, the default build task configures and builds with CMake.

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
directory. If it is absent or invalid, Aegis uses the local defaults. Model
selection and per-model profiles should normally be managed through `settings`.
The persisted configuration is JSON, with a top-level `model` and a `profiles`
object keyed by exact model tag. Its top-level fields also contain the active
profile for backward compatibility. Other connection settings are:

```json
{
  "endpoint": "http://127.0.0.1:11434",
  "model": "gpt-oss:20b",
  "timeout_seconds": 120,
  "profiles": {
    "gpt-oss:20b": {
      "temperature": 0.2,
      "max_tokens": 512,
      "context_size": 4096,
      "history_turn_limit": 12,
      "tool_mode": "auto",
      "thinking": false
    }
  }
}
```

The endpoint must be local loopback HTTP (`127.0.0.1` or `::1`); requests
bypass configured HTTP proxies. The endpoint may use a custom loopback port.
`timeout_seconds` must be between 1 and 3,600. Model profiles are validated
when edited in the settings menu. Legacy top-level model/profile settings are
migrated into the per-model profile map when loaded.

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
confirmation, and `/model <name>` to change the active model during a chat.
Use `/model` without a name to show the current model. Use the `settings`
command to browse installed models and edit the active profile.

## Limitations and future work

- Requests are synchronous and non-streaming. A request can occupy the
  assistant until it completes or reaches its configured timeout.
- Timers run synchronously in the terminal; the assistant is unavailable
  during the countdown, although `q` cancels it.
- History trimming removes old complete turns but does not summarize them.
  The selected profile's turn limit is a simple bound and does not estimate
  token usage, so choose a suitable context size and history limit for each
  model.
- Structured-output tool calling is model dependent and may fail even when
  the model supports ordinary conversation. Use the live compatibility runner
  and prefer native mode for models that demonstrate reliable native calls.
- Atomic writes prevent partial files, but concurrent Aegis processes are not
  locked; the last writer can overwrite newer state from another instance.
- The terminal implementation uses POSIX terminal APIs and is intended for
  macOS/Linux, not native Windows.
- Automated CTest tests do not require Ollama. The live compatibility runner
  requires Ollama running locally and performs real inference against selected
  installed models; results can vary between model versions and runs.

Possible future work includes token-aware context management, conversation
summarization, cross-process state locking, broader mock-HTTP tests, and a
portability layer for terminal input.
