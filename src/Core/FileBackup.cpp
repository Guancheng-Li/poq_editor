#include "Core/FileBackup.h"

#include <windows.h>

#include <cstdio>

namespace poq {
namespace FileBackup {

std::string timestamp_text() {
  SYSTEMTIME local_time{};
  ::GetLocalTime(&local_time);
  char text[32];
  std::snprintf(text, sizeof(text), "%04u%02u%02u%02u%02u%02u",
                static_cast<unsigned>(local_time.wYear), static_cast<unsigned>(local_time.wMonth),
                static_cast<unsigned>(local_time.wDay), static_cast<unsigned>(local_time.wHour),
                static_cast<unsigned>(local_time.wMinute),
                static_cast<unsigned>(local_time.wSecond));
  return text;
}

std::wstring make_backup_path(const std::wstring& source_path) {
  if (source_path.empty()) return std::wstring();
  const std::string stamp = timestamp_text();
  std::wstring path = source_path;
  path += L".";
  for (char digit : stamp) path.push_back(static_cast<wchar_t>(digit));
  path += L".bak";
  return path;
}

bool create_backup(const std::wstring& source_path, std::wstring* backup_path) {
  if (source_path.empty()) return false;
  const std::wstring target_path = make_backup_path(source_path);
  if (target_path.empty()) return false;
  // bFailIfExists = TRUE: 同一秒重复打开同一文件时报失败, 不覆盖已生成的那份备份。
  if (!::CopyFileW(source_path.c_str(), target_path.c_str(), TRUE)) return false;
  if (backup_path) *backup_path = target_path;
  return true;
}

}  // namespace FileBackup
}  // namespace poq
