#pragma once

#include <string>

namespace poq {

void track_backup(const std::wstring& source, const std::wstring& backup);

// Returns false when a backup cleanup prompt is scheduled for the next frame.
bool allow_window_close();
void poll_backup_close_prompt();

}  // namespace poq
