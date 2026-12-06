// Runs the production x86 hook and memory APIs against this disposable process.
#include <windows.h>

#include <shobjidl.h>

#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "Core/Characters.h"
#include "Core/GameModder.h"
#include "Core/GmCmdInternal.h"
#include "UI/DialogDirectories.h"
#include "UI/ItemCaptureState.h"

#if !defined(_M_IX86)
#error MemoryRt must be built as Win32 to execute the game's x86 capture code.
#endif

namespace {

const char g_position_name[] = "UI_Pos";
uint32_t g_observed_ecx = 0;
uint32_t g_observed_flags = 0;
uint32_t g_observed_name = 0;
int g_failures = 0;
uint32_t g_permission_player = 0;
uint32_t g_permission_rights = 2;
uint32_t g_current_gm_player = 0;

int __cdecl test_gm_dispatch(const char* token, const char*) {
  if (token[0] == 't') ::Sleep(250);
  return token[0] == 'r' ? -1 : 1;
}

struct ChildCaptureState {
  volatile LONG ready = 0;
  volatile LONG stop = 0;
  volatile LONG request = 0;
  volatile LONG completed = 0;
  volatile LONG heartbeat = 0;
  uint32_t first_item = 0;
  uint32_t second_item = 0;
};

poq::OffsetsConfig test_configuration(bool steam);

// The first five bytes exactly match both supported item getters.
__declspec(naked) uint32_t test_item_hook() {
  __asm {
    mov eax, [esi + eax * 4 + 30h]
    pop esi
    mov g_observed_ecx, ecx
    pushfd
    pop g_observed_flags
    ret
  }
}

__declspec(naked) uint32_t invoke_item_hook(uintptr_t) {
  __asm {
    push esi
    mov esi, [esp + 8]
    xor eax, eax
    mov ecx, 13572468h
    jmp test_item_hook
  }
}

// A real thiscall setter: two stack arguments, ret 8, and a clobbered ECX.
__declspec(naked) uint32_t test_position_setter() {
  __asm {
    mov eax, [esp + 4]
    mov g_observed_name, eax
    mov eax, [esp + 8]
    mov [ecx + 148h], eax
    mov ecx, 24681357h
    mov eax, 46h
    cmp eax, eax
    ret 8
  }
}

__declspec(naked) uint32_t invoke_position_event(uintptr_t, uint32_t) {
  __asm {
    mov ecx, [esp + 4]
    push [esp + 8]
    push offset g_position_name
    call test_position_setter
    mov g_observed_ecx, ecx
    pushfd
    pop g_observed_flags
    ret
  }
}

uintptr_t position_call_address() {
  return reinterpret_cast<uintptr_t>(&invoke_position_event) + 13;
}

void check(bool passed, const char* description) {
  std::printf("[%s] %s\n", passed ? "PASS" : "FAIL", description);
  if (!passed) {
    ++g_failures;
  }
}

void expect_failure(const std::function<void()>& action, const char* description) {
  try {
    action();
    check(false, description);
  } catch (const std::exception& error) {
    std::printf("  rejected: %s\n", error.what());
    check(true, description);
  }
}

void put_word(std::vector<unsigned char>& bytes, size_t offset, uint32_t value) {
  std::memcpy(bytes.data() + offset, &value, sizeof(value));
}

std::vector<unsigned char> make_item(uint32_t identifier) {
  std::vector<unsigned char> bytes(0x500);
  put_word(bytes, 0x1c, 101);
  put_word(bytes, 0x20, identifier);
  put_word(bytes, 0x30, 0x12345678);
  put_word(bytes, 0xfc, 8);
  return bytes;
}

int run_capture_child(const char* mapping_name) {
  const HANDLE mapping = ::OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, mapping_name);
  if (mapping == nullptr) return 2;
  auto* state = static_cast<ChildCaptureState*>(
      ::MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(ChildCaptureState)));
  if (state == nullptr) {
    ::CloseHandle(mapping);
    return 3;
  }
  const auto first = make_item(2001);
  const auto second = make_item(2002);
  state->first_item = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(first.data()));
  state->second_item = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(second.data()));
  ::InterlockedExchange(&state->ready, 1);
  while (::InterlockedCompareExchange(&state->stop, 0, 0) == 0) {
    const LONG requested = ::InterlockedCompareExchange(&state->request, 0, 0);
    if (requested != ::InterlockedCompareExchange(&state->completed, 0, 0)) {
      if (requested == 1) invoke_position_event(state->first_item, 300);
      if (requested == 2) invoke_item_hook(state->second_item);
      if (requested == 3) invoke_position_event(state->second_item, 300);
      ::InterlockedExchange(&state->completed, requested);
    }
    ::InterlockedIncrement(&state->heartbeat);
    ::Sleep(1);
  }
  ::UnmapViewOfFile(state);
  ::CloseHandle(mapping);
  return 0;
}

void wait_until(const std::function<bool()>& ready) {
  const ULONGLONG deadline = ::GetTickCount64() + 3000;
  while (!ready()) {
    if (::GetTickCount64() >= deadline) {
      throw std::runtime_error("Timed out waiting for the disposable capture child.");
    }
    ::Sleep(2);
  }
}

void exercise_remote_gm(poq::ProcessMemory& memory, const std::string& module, HANDLE process) {
  using namespace poq::gm_cmd;
  const uintptr_t local_base = reinterpret_cast<uintptr_t>(::GetModuleHandleW(nullptr));
  const auto remote_base = poq::ProcessMemory::find_module_base(memory.target_pid(), module);
  if (!remote_base) throw std::runtime_error("Cannot locate the GM regression image.");
  GmVersion version;
  version.mod = module;
  version.player_ptr =
      static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&g_permission_player) - local_base);
  version.user0 =
      static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&g_permission_rights) - local_base);
  version.rights = 0;
  version.cur_ptr =
      static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&g_current_gm_player) - local_base);
  version.dispatch =
      static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&test_gm_dispatch) - local_base);
  const uintptr_t player = memory.alloc(0x1000, 0x50000000);
  memory.write_u_int32(*remote_base + version.player_ptr, static_cast<uint32_t>(player));
  memory.write_u_int32(player + detail::kOffPlayerLev, 2);
  Ctx context{memory, memory.target_pid(), *remote_base, 0, &version};
  detail::write_permissions(context, 9);
  check(memory.read_u_int32(player + detail::kOffPlayerLev) == 9 &&
            memory.read_u_int32(*remote_base + version.user0) == 9,
        "GM permission activation verifies both the player level and user rights");
  detail::write_permissions(context, 1);
  check(memory.read_u_int32(player + detail::kOffPlayerLev) == 1 &&
            memory.read_u_int32(*remote_base + version.user0) == 1,
        "GM permission restoration verifies both fields");
  memory.write_u_int32(*remote_base + version.player_ptr, 0);
  expect_failure([&] { detail::write_permissions(context, 9); },
                 "GM permission activation rejects a missing player before any writes");
  check(memory.read_u_int32(*remote_base + version.user0) == 1,
        "a rejected GM permission activation leaves user rights unchanged");
  memory.write_u_int32(*remote_base + version.player_ptr, static_cast<uint32_t>(player));
  const uintptr_t rights_offset = version.user0;
  void* reserved = ::VirtualAllocEx(process, nullptr, 0x1000, MEM_RESERVE, PAGE_NOACCESS);
  if (reserved == nullptr)
    throw std::runtime_error("Cannot reserve the unreadable rights fixture.");
  version.user0 = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(reserved) - *remote_base);
  expect_failure([&] { detail::write_permissions(context, 9); },
                 "GM snapshots every permission field before changing the player level");
  check(memory.read_u_int32(player + detail::kOffPlayerLev) == 1,
        "an unreadable rights field cannot leave partial GM activation behind");
  version.user0 = rights_offset;
  ::VirtualFreeEx(process, reserved, 0, MEM_RELEASE);

  const auto success = detail::dispatch_direct(context, "ok", "", 1000, true);
  detail::require_dispatch_success(success);
  check(success.value == 1, "the production x86 GM stub calls a real cdecl handler and returns");
  const auto rejected = detail::dispatch_direct(context, "reject", "", 1000, true);
  expect_failure([&] { detail::require_dispatch_success(rejected); },
                 "a real signed GM rejection is reported as failure");
  const auto timeout = detail::dispatch_direct(context, "timeout", "", 1, true);
  check(timeout.timed_out, "a slow GM handler times out without killing the remote thread");
  expect_failure([&] { detail::dispatch_direct(context, "ok", "", 1000, true); },
                 "a pending GM handler blocks a second dispatch");
  wait_until([&] {
    try {
      detail::refresh_context(context);
      return true;
    } catch (const std::exception&) {
      return false;
    }
  });
  detail::require_dispatch_success(detail::dispatch_direct(context, "ok", "", 1000, true));
  check(true, "GM dispatch resumes after the retained remote handler completes");
  memory.free(player);
}

void exercise_remote_capture() {
  std::printf("\n== remote event capture and suspended writes\n");
  const std::string mapping_name = "Local\\PoqCaptureRt-" + std::to_string(::GetCurrentProcessId());
  struct ChildGuard {
    HANDLE mapping = nullptr;
    ChildCaptureState* state = nullptr;
    PROCESS_INFORMATION process{};
    ~ChildGuard() {
      if (state != nullptr) ::InterlockedExchange(&state->stop, 1);
      if (process.hProcess != nullptr) {
        if (::WaitForSingleObject(process.hProcess, 3000) != WAIT_OBJECT_0) {
          ::TerminateProcess(process.hProcess, 9);
          ::WaitForSingleObject(process.hProcess, 3000);
        }
        ::CloseHandle(process.hThread);
        ::CloseHandle(process.hProcess);
      }
      if (state != nullptr) ::UnmapViewOfFile(state);
      if (mapping != nullptr) ::CloseHandle(mapping);
    }
  } child;
  child.mapping = ::CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                       sizeof(ChildCaptureState), mapping_name.c_str());
  if (child.mapping == nullptr) throw std::runtime_error("Cannot create the capture test mapping.");
  child.state = static_cast<ChildCaptureState*>(
      ::MapViewOfFile(child.mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(ChildCaptureState)));
  if (child.state == nullptr) throw std::runtime_error("Cannot map the capture test state.");
  wchar_t executable[MAX_PATH]{};
  ::GetModuleFileNameW(nullptr, executable, MAX_PATH);
  std::wstring command = L"\"" + std::wstring(executable) + L"\" --capture-child ";
  command.append(mapping_name.begin(), mapping_name.end());
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  if (::CreateProcessW(executable, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                       nullptr, nullptr, &startup, &child.process) == 0) {
    throw std::runtime_error("Cannot launch the disposable capture child.");
  }
  auto& shared = *child.state;
  wait_until([&] { return ::InterlockedCompareExchange(&shared.ready, 0, 0) != 0; });
  poq::GameModder modder(test_configuration(false));
  modder.initialize(child.process.dwProcessId);
  auto& memory = modder.mem();
  const auto& hook = modder.config().current().hook;
  const uintptr_t hook_address =
      *poq::ProcessMemory::find_module_base(child.process.dwProcessId, hook.module) + hook.offset;
  const auto original_call = memory.read(hook_address, 5);
  modder.begin_item_capture();
  const auto send_event = [&](LONG request) {
    ::InterlockedExchange(&shared.request, request);
    wait_until([&] { return ::InterlockedCompareExchange(&shared.completed, 0, 0) == request; });
  };
  send_event(1);
  const auto target = modder.capture_item_target();
  send_event(2);
  check(modder.capture_item_target().base == shared.first_item,
        "remote pickup A followed by hover B still reads A");
  LONG paused_heartbeat = 0;
  memory.run_while_suspended([&] {
    paused_heartbeat = ::InterlockedCompareExchange(&shared.heartbeat, 0, 0);
    modder.require_item_target(target);
    poq::BasicState replacement;
    replacement.ints["重量"] = 12;
    modder.write_basic_fields(target.base, replacement);
    ::Sleep(20);
    check(paused_heartbeat == ::InterlockedCompareExchange(&shared.heartbeat, 0, 0) &&
              memory.read_u_int32(target.base + 0xf8) == 12,
          "the game thread cannot change the validated object during writes");
  });
  wait_until(
      [&] { return ::InterlockedCompareExchange(&shared.heartbeat, 0, 0) != paused_heartbeat; });
  expect_failure(
      [&] {
        memory.run_while_suspended([&] {
          paused_heartbeat = ::InterlockedCompareExchange(&shared.heartbeat, 0, 0);
          throw std::runtime_error("intentional suspended-operation failure");
        });
      },
      "suspended operations propagate errors");
  wait_until(
      [&] { return ::InterlockedCompareExchange(&shared.heartbeat, 0, 0) != paused_heartbeat; });
  check(true, "game threads resume after a failed memory operation");
  send_event(3);
  expect_failure(
      [&] {
        memory.run_while_suspended([&] {
          modder.require_item_target(target);
          memory.write_u_int32(target.base + 0xf8, 99);
        });
      },
      "a remote item switch rejects the stale snapshot before writing");
  check(memory.read_u_int32(target.base + 0xf8) == 12,
        "rejecting a stale remote save leaves the original item untouched");
  exercise_remote_gm(memory, hook.module, child.process.hProcess);
  const uintptr_t capture_slot = modder.cur_item_slot_addr();
  const auto closed = modder.close();
  poq::ProcessMemory inspector;
  inspector.open(child.process.dwProcessId);
  check(closed.hook_restored && closed.cave_retained && !closed.cave_freed &&
            inspector.read(hook_address, 5) == original_call &&
            inspector.read_u_int32(capture_slot) == shared.second_item,
        "remote close restores the native CALL and retains code for in-flight returns");
}

poq::OffsetsConfig test_configuration(bool steam) {
  auto config = poq::OffsetsConfig::default_config();
  config.set_current(steam ? "mode1" : "mode0");
  auto& mode = config.modes[config.current_mode];
  char executable[MAX_PATH]{};
  ::GetModuleFileNameA(nullptr, executable, MAX_PATH);
  const std::string path(executable);
  const std::string module = path.substr(path.find_last_of("\\/") + 1);
  const uintptr_t base = reinterpret_cast<uintptr_t>(::GetModuleHandleW(nullptr));
  mode.hook.module = module;
  mode.hook.offset = static_cast<uint32_t>(position_call_address() - base);
  mode.hook.setter_offset =
      static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&test_position_setter) - base);
  mode.hook.position_name_offset =
      static_cast<uint32_t>(reinterpret_cast<uintptr_t>(g_position_name) - base);
  return config;
}

void exercise_initialization(bool steam) {
  std::printf("\n== %s process initialization independence\n", steam ? "Steam" : "v1.30");
  auto configuration = test_configuration(steam);
  const auto valid_hook = configuration.current().hook;
  configuration.modes[configuration.current_mode].hook.module = "missing-item-module.dll";
  poq::GameModder modder(configuration);
  expect_failure([&] { modder.begin_item_capture(); },
                 "item capture before initialization requires a process connection");
  modder.initialize(::GetCurrentProcessId());
  auto& memory = modder.mem();
  const uintptr_t hook_address = position_call_address();
  const auto original_hook = memory.read(hook_address, 5);
  check(memory.is_open() && modder.pid() == ::GetCurrentProcessId() && !modder.is_injected() &&
            original_hook.front() == 0xe8,
        "initialization connects without items or a valid item hook module");

  const uintptr_t character = memory.alloc(0x1000);
  memory.write(character, std::vector<unsigned char>(0x1000));
  memory.write_u_int32(character + 0x0c, 17);
  memory.write_u_int32(character + 0x30, 320);
  memory.write_u_int32(character + 0x34, 500);
  memory.write_u_int32(character + 0x48, 42);
  const auto character_read_works = [&] {
    const auto attributes = poq::read_all_char(memory, character);
    return attributes.at("等级").lo == 17 && attributes.at("生命").lo == 320 &&
           attributes.at("生命").hi == 500 && attributes.at("力量").lo == 42;
  };
  check(character_read_works(), "character memory fields load before any item capture");
  expect_failure([&] { modder.begin_item_capture(); },
                 "missing item module is reported only when requesting item capture");
  check(memory.is_open() && character_read_works(),
        "item module failure keeps the process connected and character fields readable");

  auto& hook = modder.config().modes[modder.config().current_mode].hook;
  hook = valid_hook;
  hook.position_name_offset += 1;
  expect_failure([&] { modder.begin_item_capture(); },
                 "a call without the exact UI_Pos name is rejected");
  check(memory.is_open() && !modder.is_injected() &&
            memory.read(hook_address, 5) == original_hook && character_read_works(),
        "failed item preparation rolls back without blocking character memory reads");

  const uintptr_t unreadable_name = memory.alloc(0x1000);
  DWORD old_protection = 0;
  if (!::VirtualProtect(reinterpret_cast<void*>(unreadable_name), 0x1000, PAGE_NOACCESS,
                        &old_protection)) {
    throw std::runtime_error("cannot protect the synthetic UI_Pos name");
  }
  hook = valid_hook;
  hook.position_name_offset = static_cast<uint32_t>(
      unreadable_name - reinterpret_cast<uintptr_t>(::GetModuleHandleW(nullptr)));
  modder.initialize(::GetCurrentProcessId());
  check(memory.is_open() && character_read_works() && !modder.is_injected(),
        "connecting does not read an inaccessible item property name");
  std::optional<poq::GameModder::ItemTarget> loaded_target;
  check(poq::refresh_item_capture_state(modder, loaded_target) == 0 && !modder.is_injected(),
        "idle UI updates do not inspect unprepared item events");
  expect_failure([&] { modder.begin_item_capture(); },
                 "an unreadable UI_Pos name prevents only item preparation");
  check(memory.is_open() && character_read_works() && memory.read(hook_address, 5) == original_hook,
        "unreadable item state leaves the character connection and original hook intact");
  DWORD ignored = 0;
  ::VirtualProtect(reinterpret_cast<void*>(unreadable_name), 0x1000, old_protection, &ignored);

  hook = valid_hook;
  modder.begin_item_capture();
  check(modder.is_injected() && modder.get_item_pointer() == 0 && character_read_works(),
        "initialization prepares capture before any item is held");
  const uintptr_t slot = modder.cur_item_slot_addr();
  memory.write_u_int32(slot, 0xffffffff);
  modder.initialize(::GetCurrentProcessId());
  check(memory.is_open() && memory.read_u_int32(slot) == 0xffffffff && character_read_works(),
        "reinitialization ignores an invalid captured item pointer");
  memory.free(character);
  memory.free(unreadable_name);
  const auto closed = modder.close();
  check(closed.hook_restored && closed.cave_freed,
        "the prepared event CALL is restored on disconnect");
}

void exercise_capture(bool steam) {
  std::printf("\n== %s capture and memory tests\n", steam ? "Steam" : "v1.30");
  poq::GameModder modder(test_configuration(steam));
  modder.initialize(::GetCurrentProcessId());
  modder.begin_item_capture();
  auto& memory = modder.mem();
  const uintptr_t first = memory.alloc(0x1000);
  const uintptr_t second = memory.alloc(0x1000);
  const uintptr_t unrelated = memory.alloc(0x1000);
  memory.write(first, make_item(1001));
  memory.write(second, make_item(1002));
  memory.write(unrelated, make_item(1003));
  memory.write_u_int32(unrelated + 0x1c, 102);

  invoke_item_hook(first);
  check(modder.get_item_pointer() == 0, "a getter before pickup cannot capture an item");
  invoke_item_hook(unrelated);
  check(modder.get_item_pointer() == 0, "unrelated getters cannot create a captured item");
  check(invoke_position_event(first, 300) == 70 && memory.read_u_int32(first + 0x148) == 300,
        "the dedicated position event preserves the original setter and its return value");
  check(g_observed_ecx == 0x24681357 && (g_observed_flags & 0x8d5) == 0x44,
        "the event wrapper preserves the setter's ECX, flags, and ret 8 stack convention");
  check(g_observed_name == reinterpret_cast<uintptr_t>(g_position_name),
        "the native setter receives the original UI_Pos property name");
  const auto first_target = modder.capture_item_target();
  invoke_item_hook(second);
  modder.begin_item_capture();
  check(modder.get_item_pointer() == first &&
            modder.capture_item_target().capture_serial == first_target.capture_serial,
        "pick up A, hover B, then Read returns A without clearing or waiting for another event");
  modder.require_item_target(first_target);

  std::optional<poq::GameModder::ItemTarget> loaded_target = first_target;
  check(poq::refresh_item_capture_state(modder, loaded_target) == first && loaded_target,
        "idle UI updates retain a snapshot while the same item stays held");
  // A release through another engine path changes UI_Pos even without the hooked call.
  memory.write_u_int32(first + 0x148, 5);
  expect_failure([&] { modder.require_item_target(first_target); },
                 "a position change outside the hook invalidates the saved target");
  const auto first_before_save = memory.read(first, 0x500);
  invoke_position_event(second, 300);
  const auto second_before_save = memory.read(second, 0x500);
  loaded_target.reset();
  check(poq::refresh_item_capture_state(modder, loaded_target) == second && !loaded_target,
        "the next pickup does not restore save eligibility until an explicit read");
  auto second_target = modder.capture_item_target();
  check(second_target.base == second, "second pickup captures a different item");
  expect_failure(
      [&] {
        modder.require_item_target(first_target);
        poq::BasicState replacement;
        replacement.ints["重量"] = 99;
        modder.write_basic_fields(first_target.base, replacement);
      },
      "saving the previous item snapshot after a new pickup is rejected");
  check(memory.read(first, 0x500) == first_before_save &&
            memory.read(second, 0x500) == second_before_save,
        "a rejected stale target writes neither A nor B's fields");
  for (int iteration = 0; iteration < 6; ++iteration) {
    modder.begin_item_capture();
    invoke_item_hook(first);
    const auto repeated_target = modder.capture_item_target();
    check(repeated_target.base == second &&
              repeated_target.capture_serial == second_target.capture_serial &&
              modder.read_attributes(second).empty() &&
              modder.read_basic_fields(second).ints.at("道具ID") == 1002,
          "repeated Read preserves the captured object and sequence without a deadline");
  }
  invoke_position_event(second, 300);
  expect_failure([&] { modder.require_item_target(second_target); },
                 "a new event for the same address and position still revokes the old snapshot");
  second_target = modder.capture_item_target();
  modder.initialize(::GetCurrentProcessId());
  check(modder.is_injected() && modder.is_hook_injected(::GetCurrentProcessId()),
        "process reinitialization retains existing capture metadata without inspecting items");
  expect_failure([&] { modder.require_item_target(second_target); },
                 "a snapshot from an earlier initialization is rejected");
  const auto reused_target = modder.capture_item_target();
  memory.write_u_int32(second + 0x20, 9002);
  expect_failure([&] { modder.require_item_target(reused_target); },
                 "a reused object address with a different identity is rejected");
  memory.write_u_int32(second + 0x20, 1002);

  const uintptr_t node = memory.alloc(0x1000);
  std::vector<unsigned char> node_bytes(0x40);
  put_word(node_bytes, 8, 0xffffffff);
  put_word(node_bytes, 0x0c, 4);
  put_word(node_bytes, 0x10, 1);
  memory.write(node, node_bytes);
  memory.write_u_int32(second + 0x45c, static_cast<uint32_t>(node));
  check(modder.read_attributes(second).size() == 1, "a complete native affix is readable");
  memory.write_u_int32(node, 0xffffffff);
  auto preserved_property = modder.read_attributes(second);
  preserved_property.front().attr_id = 0x800;
  modder.write_attributes(second, preserved_property);
  check(modder.read_attributes(second).front().attr_id == 0x800,
        "legacy minus-one terminators and unknown attribute IDs are preserved");
  memory.write_u_int32(node, static_cast<uint32_t>(node));
  const auto cycle_before = memory.read(node, 0x40);
  expect_failure([&] { modder.read_attributes(second); },
                 "a cyclic list is an explicit read error");
  expect_failure([&] { modder.write_attributes(second, {}); },
                 "a cyclic list cannot be silently truncated");
  check(memory.read(node, 0x40) == cycle_before, "rejected cycle writes leave the node unchanged");
  memory.write_u_int32(node, 0);
  DWORD old_protection = 0;
  ::VirtualProtect(reinterpret_cast<void*>(node), 0x1000, PAGE_NOACCESS, &old_protection);
  expect_failure([&] { modder.read_attributes(second); },
                 "an unreadable node cannot become an empty successful read");
  expect_failure([&] { modder.write_attributes(second, {}); },
                 "an unreadable node prevents deletion");
  DWORD ignored = 0;
  ::VirtualProtect(reinterpret_cast<void*>(node), 0x1000, old_protection, &ignored);
  const auto before_bad_value = memory.read(node, 0x40);
  auto invalid_property = modder.read_attributes(second);
  invalid_property.front().value = std::numeric_limits<float>::quiet_NaN();
  expect_failure([&] { modder.write_attributes(second, invalid_property); },
                 "a nonfinite pending value is rejected before node writes");
  check(memory.read(node, 0x40) == before_bad_value,
        "rejected attribute values leave existing node bytes unchanged");

  const uintptr_t string_buffer = memory.alloc(0x1000);
  const std::vector<unsigned char> guarded_name{0xb2, 0xe2, 0xca, 0xd4, 0, 0x7e, 0x7d};
  memory.write(string_buffer, guarded_name);
  memory.write_u_int32(second + 0x28, static_cast<uint32_t>(string_buffer));
  poq::BasicState names;
  names.strs["道具名字"] = "abcdef";
  expect_failure([&] { modder.write_basic_fields(second, names); },
                 "UTF-8 length cannot extend the remote GBK string capacity");
  check(memory.read(string_buffer, static_cast<int>(guarded_name.size())) == guarded_name,
        "rejected longer name preserves the terminator and guard bytes");
  names.strs["道具名字"] = "abcd";
  modder.write_basic_fields(second, names);
  const auto short_name = memory.read(string_buffer, 7);
  check(short_name == std::vector<unsigned char>({'a', 'b', 'c', 'd', 0, 0x7e, 0x7d}),
        "a fitting replacement preserves guard bytes");
  memory.write_u_int32(second + 0x28, 1);
  expect_failure([&] { modder.write_basic_fields(second, names); },
                 "an unreadable name buffer is not overwritten with an empty string");
  memory.write_u_int32(second + 0x28, 0);

  memory.write_u_int32(first + 0x45c, 0);
  memory.write_u_int32(second + 0x45c, 0);
  poq::ItemProperty property(0, 4, 0, 1, 0, 12.0f);
  check(modder.write_attributes(first, {property}) == std::make_pair(1, 0),
        "a new item affix is linked from the editor pool");
  const uint32_t first_pool_node = memory.read_u_int32(first + 0x45c);
  const auto first_pool_bytes = memory.read(first_pool_node, 0x40);
  check(modder.reset_pool(), "reset rotates a pool that was published to an item");
  property.value = 24.0f;
  check(modder.write_attributes(second, {property}) == std::make_pair(1, 0),
        "another item receives its own pool slot");
  const uint32_t second_pool_node = memory.read_u_int32(second + 0x45c);
  check(
      first_pool_node != second_pool_node && memory.read(first_pool_node, 0x40) == first_pool_bytes,
      "pool reset cannot alias or erase an earlier item's affix");
  const auto closed = modder.close();
  check(closed.hook_restored && closed.cave_freed && closed.pool_retained &&
            !modder.is_injected() && modder.cur_item_slot_addr() == 0,
        "close resets capture metadata and retains still-linked pool nodes");
  poq::ProcessMemory inspector;
  inspector.open(::GetCurrentProcessId());
  check(inspector.read(first_pool_node, 0x40) == first_pool_bytes &&
            inspector.read_float(second_pool_node + 0x20) == 24.0f,
        "both items retain readable affixes after the editor disconnects");
  for (uintptr_t address : {first, second, unrelated, node, string_buffer}) {
    inspector.free(address);
  }
  // Published pools intentionally last until this disposable process exits.
}

void exercise_directories() {
  std::printf("\n== session directory priority tests\n");
  struct ShellComScope {
    HRESULT result = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ~ShellComScope() {
      if (SUCCEEDED(result)) {
        ::CoUninitialize();
      }
    }
  } shell_com;
  if (FAILED(shell_com.result)) {
    throw std::runtime_error("Cannot initialize the directory shell regression.");
  }
  const auto shell_accepts_directory = [](const std::wstring& directory) {
    IShellItem* folder = nullptr;
    const HRESULT result =
        ::SHCreateItemFromParsingName(directory.c_str(), nullptr, IID_PPV_ARGS(&folder));
    if (folder != nullptr) {
      folder->Release();
    }
    return SUCCEEDED(result);
  };
  wchar_t temporary[MAX_PATH]{};
  ::GetTempPathW(MAX_PATH, temporary);
  const auto root = std::filesystem::path(temporary) /
                    (L"poq-directory-rt-" + std::to_wstring(::GetCurrentProcessId()));
  const auto steam = root / L"steam";
  const auto version130 = root / L"version130";
  const auto custom = root / L"custom";
  const auto editor = root / L"editor";
  for (const auto& directory : {steam / L"System/user", steam / L"System/game", steam / L"data",
                                version130 / L"System/user", version130 / L"System/game",
                                version130 / L"data", custom, editor}) {
    std::filesystem::create_directories(directory);
  }
  poq::DialogDirectoryState state;
  const poq::DialogDirectoryState::ProcessKey first_process{111, 100};
  const poq::DialogDirectoryState::ProcessKey next_process{222, 200};
  const poq::DialogDirectoryState::ProcessKey reused_pid{111, 300};
  for (const auto& choice : std::array<std::pair<poq::GameDirectory, const wchar_t*>, 3>{
           {{poq::GameDirectory::Use, L"System/user"},
            {poq::GameDirectory::Gam, L"System/game"},
            {poq::GameDirectory::H2, L"data"}}}) {
    const auto index = static_cast<size_t>(choice.first);
    check(
        std::filesystem::path(state.initial_directory(first_process, choice.first, steam.wstring(),
                                                      editor.wstring())) == steam / choice.second,
        "initialized executable selects its USE, GAM, or H2 directory");
    check(shell_accepts_directory(state.initial_directory(first_process, choice.first,
                                                          steam.wstring(), editor.wstring())) &&
              shell_accepts_directory(state.initial_directory(
                  next_process, choice.first, version130.wstring(), editor.wstring())),
          "Windows Shell accepts both versions' generated USE, GAM and H2 directories");
    state.history[first_process][index] = custom.wstring();
    check(state.initial_directory(first_process, choice.first, steam.wstring(), editor.wstring()) ==
              custom.wstring(),
          "a choice in this process takes priority over the game default");
    check(std::filesystem::path(state.initial_directory(next_process, choice.first,
                                                        version130.wstring(), editor.wstring())) ==
                  version130 / choice.second &&
              std::filesystem::path(state.initial_directory(
                  reused_pid, choice.first, version130.wstring(), editor.wstring())) ==
                  version130 / choice.second,
          "version changes and reused PIDs do not inherit the Steam directory");
    const poq::DialogDirectoryState restarted_editor;
    check(std::filesystem::path(restarted_editor.initial_directory(
              first_process, choice.first, steam.wstring(), editor.wstring())) ==
              steam / choice.second,
          "editor restart discards remembered folders");
  }
  std::filesystem::remove(custom);
  check(std::filesystem::path(state.initial_directory(first_process, poq::GameDirectory::Use,
                                                      steam.wstring(), editor.wstring())) ==
            steam / L"System/user",
        "a deleted remembered folder falls back to the initialized game");
  check(state.initial_directory({0, 0}, poq::GameDirectory::Use, {}, editor.wstring()) ==
            editor.wstring(),
        "without initialization or history the editor folder is used");
  check(shell_accepts_directory(
            state.initial_directory({0, 0}, poq::GameDirectory::Use, {}, editor.wstring())),
        "Windows Shell accepts the editor directory without game initialization");
  std::filesystem::remove_all(root);
}

}  // namespace

int main(int argument_count, char* arguments[]) {
  if (argument_count == 3 && std::strcmp(arguments[1], "--capture-child") == 0) {
    return run_capture_child(arguments[2]);
  }
  try {
    exercise_remote_capture();
    exercise_directories();
    exercise_initialization(false);
    exercise_initialization(true);
    exercise_capture(false);
    exercise_capture(true);
  } catch (const std::exception& error) {
    std::printf("[FAIL] unexpected exception: %s\n", error.what());
    return 1;
  }
  std::printf("\nMemoryRt: %d failures\n", g_failures);
  return g_failures == 0 ? 0 : 1;
}
