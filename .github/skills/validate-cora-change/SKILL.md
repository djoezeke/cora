---
name: validate-cora-change
description: "Configure, build, test, format, and lint Cora compiler changes with CMake, Ninja, CTest, clang-format, and clang-tidy. Use before reporting a C++ or compiler change complete."
argument-hint: "Name the changed files or compiler subsystem"
---

# Validate a Cora Change

Run checks appropriate to the changed files; do not claim a check passed if it
was skipped or unavailable.

## Procedure

1. If no configured Ninja build exists, configure one from the repository root:

   ```sh
   cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
   ```

   Keep an existing build directory's generator/compiler. Use another build
   directory if you need a different toolchain.
2. Build the project:

   ```sh
   cmake --build build --parallel
   ```
3. Run the focused CTest target(s), then the full suite when practical:

   ```sh
   ctest --test-dir build --output-on-failure
   ```

4. Format-check changed C++ files with the repository configuration:

   ```sh
   clang-format --dry-run --Werror <changed-C++-files>
   ```

5. When `build/compile_commands.json` is available, run clang-tidy on changed
   C++ implementation files:

   ```sh
   clang-tidy -p build <changed-cpp-files>
   ```

6. Inspect the final diff and `git status`. Report exact checks and any
   environment limitation or pre-existing failure.
