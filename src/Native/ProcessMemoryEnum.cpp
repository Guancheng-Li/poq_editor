#include <windows.h>

#include <tlhelp32.h>

#include <optional>
#include <string>
#include <vector>

#include "Native/ProcessMemory.h"
#include "Native/ProcessMemoryDetail.h"

namespace poq {

using mem_detail::HandleGuard;
using mem_detail::to_lower;
using mem_detail::wide_to_utf8;

std::vector<ProcessInfo> ProcessMemory::enumerate_processes(const std::string& name_filter) {
  std::vector<ProcessInfo> list;
  HANDLE snap = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap == nullptr || snap == INVALID_HANDLE_VALUE) return list;
  HandleGuard snap_guard(snap);

  PROCESSENTRY32W pe{};
  pe.dwSize = sizeof(pe);
  if (::Process32FirstW(snap, &pe)) {
    do {
      std::string name = wide_to_utf8(pe.szExeFile);
      if (name_filter.empty()) {
        list.push_back({static_cast<unsigned int>(pe.th32ProcessID), std::move(name)});
      } else if (to_lower(name).find(to_lower(name_filter)) != std::string::npos) {
        list.push_back({static_cast<unsigned int>(pe.th32ProcessID), std::move(name)});
      }
    } while (::Process32NextW(snap, &pe));
  }
  return list;
}

namespace {

std::string module_basename_lower(const std::string& path) {
  std::string mn = path;
  size_t s = mn.find_last_of("/\\");
  if (s != std::string::npos) mn = mn.substr(s + 1);
  return to_lower(mn);
}

std::optional<std::string> poq_game_module_label(unsigned int pid) {
  for (const ModuleInfo& m : ProcessMemory::enumerate_modules(pid)) {
    const std::string mn = module_basename_lower(m.name);
    if (mn == "poq.exe") return std::string("POQ.exe");
    if (mn == "easyrpg.dll") return std::string("EasyRPG.dll");
    if (mn == "easyrpg116.dll") return std::string("EasyRPG116.dll");
  }
  return std::nullopt;
}

bool is_poq_game_executable(const std::string& name) {
  const std::string lower_name = to_lower(name);
  return lower_name.size() >= 7 && lower_name.compare(0, 3, "poq") == 0 &&
         lower_name.compare(lower_name.size() - 4, 4, ".exe") == 0 &&
         lower_name.compare(0, 9, "poqeditor") != 0;
}

}  // namespace

std::vector<ProcessInfo> ProcessMemory::enumerate_poq_targets() {
  std::vector<ProcessInfo> out;
  for (const auto& p : enumerate_processes()) {
    if (p.pid == ::GetCurrentProcessId() || to_lower(p.name).compare(0, 9, "poqeditor") == 0) {
      continue;
    }
    if (is_poq_game_executable(p.name)) {
      out.push_back(p);
      continue;
    }
    if (std::optional<std::string> mod = poq_game_module_label(p.pid)) {
      ProcessInfo q = p;
      q.game_module = *mod;
      out.push_back(std::move(q));
    }
  }
  return out;
}

std::vector<ModuleInfo> ProcessMemory::enumerate_modules(unsigned int pid) {
  std::vector<ModuleInfo> list;
  HANDLE snap = ::CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
  if (snap == nullptr || snap == INVALID_HANDLE_VALUE) return list;
  HandleGuard snap_guard(snap);
  MODULEENTRY32W me{};
  me.dwSize = sizeof(me);
  if (::Module32FirstW(snap, &me)) {
    do {
      std::string name = wide_to_utf8(me.szModule);
      list.push_back({std::move(name), reinterpret_cast<uintptr_t>(me.modBaseAddr),
                      static_cast<uint32_t>(me.modBaseSize)});
    } while (::Module32NextW(snap, &me));
  }
  return list;
}

std::optional<uintptr_t> ProcessMemory::find_module_base(unsigned int pid,
                                                         const std::string& name) {
  if (name.empty()) return std::nullopt;
  std::string target = name;
  size_t slash = target.find_last_of("/\\");
  if (slash != std::string::npos) target = target.substr(slash + 1);
  target = to_lower(target);
  const auto modules = enumerate_modules(pid);
  for (const ModuleInfo& m : modules) {
    std::string mn = m.name;
    size_t s2 = mn.find_last_of("/\\");
    if (s2 != std::string::npos) mn = mn.substr(s2 + 1);
    if (to_lower(mn) == target) return m.base;
  }
  if (target == "poq.exe") {
    for (const ProcessInfo& process : enumerate_processes()) {
      if (process.pid != pid || !is_poq_game_executable(process.name)) {
        continue;
      }
      for (const ModuleInfo& module : modules) {
        if (module_basename_lower(module.name) == to_lower(process.name)) {
          return module.base;
        }
      }
      break;
    }
  }
  return std::nullopt;
}

std::optional<std::string> ProcessMemory::find_module_path(unsigned int pid,
                                                           const std::string& name) {
  if (name.empty()) return std::nullopt;
  std::string target = name;
  size_t slash = target.find_last_of("/\\");
  if (slash != std::string::npos) target = target.substr(slash + 1);
  target = to_lower(target);
  HANDLE snap = ::CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
  if (snap == nullptr || snap == INVALID_HANDLE_VALUE) return std::nullopt;
  HandleGuard snap_guard(snap);
  MODULEENTRY32W me{};
  me.dwSize = sizeof(me);
  std::optional<std::string> out;
  if (::Module32FirstW(snap, &me)) {
    do {
      std::string mn = wide_to_utf8(me.szModule);
      size_t s2 = mn.find_last_of("/\\");
      if (s2 != std::string::npos) mn = mn.substr(s2 + 1);
      if (to_lower(mn) == target) {
        out = wide_to_utf8(me.szExePath);
        break;
      }
    } while (::Module32NextW(snap, &me));
  }
  return out;
}

}  // namespace poq
