#include "UI/DialogDirectories.h"

#include <windows.h>

#include <optional>

#include "Core/GameModder.h"
#include "Native/ProcessMemory.h"
#include "UI/App.h"
#include "UI/UiText.h"

namespace poq {
namespace {

struct DirectoryContext {
  DialogDirectoryState::ProcessKey process;
  std::wstring game_root;
};

bool is_directory(const std::wstring& path) {
  if (path.empty()) {
    return false;
  }
  const DWORD attributes = ::GetFileAttributesW(path.c_str());
  return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

std::optional<DirectoryContext> directory_context(App& app) {
  ProcessMemory& memory = app.modder().mem();
  if (!memory.is_open()) {
    return DirectoryContext{{0, 0}, {}};
  }
  if (!memory.is_process_alive()) {
    return std::nullopt;
  }

  const unsigned int process_id = memory.target_pid();
  HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process_id);
  if (process == nullptr) {
    return std::nullopt;
  }
  FILETIME creation_time{}, exit_time{}, kernel_time{}, user_time{};
  std::wstring executable(32768, L'\0');
  DWORD path_length = static_cast<DWORD>(executable.size());
  const bool queried =
      ::GetProcessTimes(process, &creation_time, &exit_time, &kernel_time, &user_time) != FALSE &&
      ::QueryFullProcessImageNameW(process, 0, executable.data(), &path_length) != FALSE;
  ::CloseHandle(process);
  // Recheck the original handle so PID reuse during the query cannot adopt another process.
  if (!queried || !memory.is_process_alive()) {
    return std::nullopt;
  }
  executable.resize(path_length);
  const size_t separator = executable.find_last_of(L"\\/");
  if (separator == std::wstring::npos) {
    return std::nullopt;
  }
  const uint64_t creation_ticks =
      (static_cast<uint64_t>(creation_time.dwHighDateTime) << 32) | creation_time.dwLowDateTime;
  return DirectoryContext{{process_id, creation_ticks}, executable.substr(0, separator + 1)};
}

std::wstring initial_directory(App& app, GameDirectory kind,
                               const std::optional<DirectoryContext>& context) {
  if (!context) {
    return app_dir_w();
  }
  return app.dialog_directories.initial_directory(context->process, kind, context->game_root,
                                                  app_dir_w());
}

void remember_directory(App& app, GameDirectory kind,
                        const std::optional<DirectoryContext>& context,
                        const std::wstring& directory) {
  if (context && is_directory(directory)) {
    app.dialog_directories.history[context->process][static_cast<size_t>(kind)] = directory;
  }
}

}  // namespace

std::string open_game_file_dialog(App& app, GameDirectory kind, const wchar_t* filter) {
  const auto context = directory_context(app);
  const std::string selection = open_file_dialog(initial_directory(app, kind, context), filter);
  if (!selection.empty()) {
    const std::wstring path = utf8_to_wide(selection);
    const size_t separator = path.find_last_of(L"\\/");
    if (separator != std::wstring::npos) {
      remember_directory(app, kind, context, path.substr(0, separator + 1));
    }
  }
  return selection;
}

std::wstring open_game_folder_dialog(App& app, GameDirectory kind) {
  const auto context = directory_context(app);
  const std::wstring selection = open_folder_dialog(initial_directory(app, kind, context));
  if (!selection.empty()) {
    remember_directory(app, kind, context, selection);
  }
  return selection;
}

}  // namespace poq
