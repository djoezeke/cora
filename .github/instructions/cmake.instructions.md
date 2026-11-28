---
description: "Use when editing CMake configuration, build targets, compiler flags, or CTest registration."
applyTo:
  - "CMakeLists.txt"
  - "**/CMakeLists.txt"
  - "**/*.cmake"
---

# CMake and Ninja Rules

- Keep the CMake C++ standard at C++17 and use target-scoped include paths,
  compile features, options, and dependencies.
- Register test executables with CTest and keep Catch2 integration consistent
  with the existing `tests/CMakeLists.txt`.
- Avoid global compiler flags and unnecessary configure-time work. Do not
  change dependency versions or fetch behavior unless the task requires it.
- Validate build-system changes with CMake configure, Ninja build, and CTest
  using the commands in the root `AGENTS.md`.
- Never edit generated files under `build/` or dependency sources to change
  project behavior.
