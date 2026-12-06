# Repository guidance

## Build

The project targets Windows with MSVC, CMake 3.16 or newer, and Dear ImGui. Dear
ImGui is intentionally external to this repository. Configure CMake with
`-DIMGUI_DIR=<path-to-imgui>`; that directory must contain `imgui.h` and the
`backends` directory.

Build and packaging on this machine go through the local `build.bat` (git-ignored
because it hard-codes tool paths), not ad-hoc `cmake` commands. Plain
`build.bat` is the development default (compile only, no archive);
`build.bat pack` additionally produces `build\Release\PoqEditor.7z`.
Keep the script working: if a change makes it unable to do its job, update the
script in the same commit instead of bypassing it. `build.bat` must stay
pure ASCII with CRLF line endings, because cmd.exe mis-parses non-ASCII bytes in
`if (...)` blocks.

`build.bat` is local-only and must not be committed or pushed. Keep
`build.bat.example` in sync whenever `build.bat` changes: the example must
preserve the same build behavior while replacing ImGui, 7-Zip, Visual Studio,
CMake, Steam, and other machine-local paths with environment variables or
`PATH_TO_*` placeholders. `build.bat.example` must also stay pure ASCII with
CRLF line endings.

Offline regression entries: `build.bat tools` builds `UseCheck` / `JsonRt` /
`AffixRt`; `build.bat use_rt [save]` runs the `.use` round-trip suite, always on
a `%TEMP%` copy so the source save is never modified.

Do not commit generated build trees, executables, object files, IDE settings,
local test corpora, or machine-specific paths. See `.gitignore` for the current
policy.

## Code conventions

Keep source files UTF-8. The CMake configuration enables strict MSVC warnings;
changes must compile cleanly with `/W4 /WX`.

Format C++ source and headers with the repository's `.clang-format` before
committing. Use the project's Clang tooling configuration in `.clang-tidy` to
run static analysis on changed C++ files, and resolve reported issues rather
than suppressing checks without a documented reason. Keep include ordering and
Win32 header guards consistent with the existing source.

## Pre-push checks

Before every push, complete both checks:

1. Run clang-format with the repository `.clang-format` over every changed C++
   source and header, then verify the result with
   `clang-format --dry-run --Werror`.
2. Audit all commits and files being pushed for sensitive or machine-specific
   data, including credentials, tokens, private keys, passwords, personal
   identifiers, local absolute paths, tool or test-sample paths, and local
   corpora. Redact or remove findings and confirm generated artifacts remain
   ignored.

Do not push until both checks pass.
