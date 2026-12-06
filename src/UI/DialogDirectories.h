#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <utility>

namespace poq {

struct App;

enum class GameDirectory { Use, Gam, H2 };

// PID zero is the offline session; live sessions include process creation time.
struct DialogDirectoryState {
  using ProcessKey = std::pair<unsigned int, uint64_t>;
  std::map<ProcessKey, std::array<std::wstring, 3>> history;

  std::wstring initial_directory(ProcessKey process, GameDirectory kind,
                                 const std::wstring& game_root,
                                 const std::wstring& editor_directory) const {
    const auto is_directory = [](const std::wstring& path) {
      std::error_code error;
      return !path.empty() && std::filesystem::is_directory(path, error);
    };
    const auto previous = history.find(process);
    const size_t index = static_cast<size_t>(kind);
    if (previous != history.end() && is_directory(previous->second[index])) {
      return previous->second[index];
    }
    if (!game_root.empty()) {
      const wchar_t* relative = kind == GameDirectory::Use   ? L"System/user"
                                : kind == GameDirectory::Gam ? L"System/game"
                                                             : L"data";
      auto directory = std::filesystem::path(game_root) / relative;
      // Shell folder parsing rejects '/' even when filesystem lookup succeeds.
      directory.make_preferred();
      if (is_directory(directory.wstring())) {
        return directory.wstring();
      }
    }
    return editor_directory;
  }
};

std::string open_game_file_dialog(App& app, GameDirectory kind, const wchar_t* filter);
std::wstring open_game_folder_dialog(App& app, GameDirectory kind);

}  // namespace poq
