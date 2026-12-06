// Win32-only regression against a disposable copy of this executable; no game required.
#include <windows.h>

#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

#include "Core/SummonScratch.h"
#include "Core/SummonSession.h"

#if !defined(_M_IX86)
#error SummonRt must be built as Win32 to exercise PE32 relocation verification.
#endif

namespace {
// Initialized data provides a stable file-backed fixture without executing patched bytes.
unsigned int fixture_words[] = {0x12345678, 0x24681357, 0x34567812, 0x45678123};

std::wstring ready_event_name(DWORD process_id) {
  return L"Local\\PoqSummonRtReady-" + std::to_wstring(process_id);
}

void require(bool condition, const char* message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

template<typename Operation>
void require_failure(Operation operation, const char* message) {
  bool failed = false;
  try {
    operation();
  } catch (const std::exception&) {
    failed = true;
  }
  require(failed, message);
}

class ChildProcess {
public:
  PROCESS_INFORMATION information{};
  explicit ChildProcess(const std::wstring& executable) {
    std::wstring command = L"\"" + executable + L"\" --child";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    require(::CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
                             CREATE_SUSPENDED, nullptr, nullptr, &startup, &information) != FALSE,
            "Cannot create regression child");
  }
  ~ChildProcess() {
    ::TerminateProcess(information.hProcess, 0);
    ::WaitForSingleObject(information.hProcess, 5000);
    ::CloseHandle(information.hThread);
    ::CloseHandle(information.hProcess);
  }
  ChildProcess(const ChildProcess&) = delete;
  ChildProcess& operator=(const ChildProcess&) = delete;
};
}  // namespace

int wmain(int argument_count, wchar_t**) {
  if (argument_count > 1) {
    HANDLE ready =
        ::OpenEventW(EVENT_MODIFY_STATE, FALSE, ready_event_name(::GetCurrentProcessId()).c_str());
    if (ready == nullptr) {
      return 2;
    }
    ::SetEvent(ready);
    ::CloseHandle(ready);
    ::Sleep(INFINITE);
    return 0;
  }
  try {
    wchar_t path[MAX_PATH]{};
    require(::GetModuleFileNameW(nullptr, path, MAX_PATH) != 0, "Cannot locate regression tool");
    ChildProcess child(path);
    HANDLE ready = ::CreateEventW(nullptr, TRUE, FALSE,
                                  ready_event_name(child.information.dwProcessId).c_str());
    require(ready != nullptr, "Cannot create child readiness event");
    ::ResumeThread(child.information.hThread);
    const DWORD readiness = ::WaitForSingleObject(ready, 10000);
    ::CloseHandle(ready);
    require(readiness == WAIT_OBJECT_0, "Regression child did not initialize");
    poq::ProcessMemory memory;
    require(memory.open(child.information.dwProcessId), "Cannot open regression child");
    const auto modules = poq::ProcessMemory::enumerate_modules(child.information.dwProcessId);
    require(!modules.empty(), "Cannot enumerate child image");
    const std::wstring executable(path);
    const auto filename = executable.substr(executable.find_last_of(L"\\/") + 1);
    const auto module_name = poq::mem_detail::wide_to_utf8(filename);
    const auto base =
        poq::ProcessMemory::find_module_base(child.information.dwProcessId, module_name);
    require(base.has_value(), "Cannot locate child image");
    const uintptr_t offset = reinterpret_cast<uintptr_t>(&fixture_words[1]) -
                             reinterpret_cast<uintptr_t>(::GetModuleHandleW(nullptr));
    const uintptr_t address = *base + offset;
    const auto original = memory.read(address, 8);
    const std::vector<poq::SummonSession::Range> ranges = {{offset, 4, true},
                                                           {offset + 4, 4, false}};
    const std::vector<unsigned char> patch = {0x11, 0x22, 0x33, 0x44};

    poq::SummonSession wrong_version;
    bool wrong_version_invoked = false;
    require_failure(
        [&] {
          wrong_version.apply(memory, *base, "MissingSummonVersion.dll", ranges, [&] {
            wrong_version_invoked = true;
            return std::string();
          });
        },
        "Missing version module was accepted");
    require_failure(
        [&] {
          wrong_version.apply(memory, *base + 0x1000, module_name.c_str(), ranges, [&] {
            wrong_version_invoked = true;
            return std::string();
          });
        },
        "Mismatched version base was accepted");
    require(!wrong_version_invoked && memory.read(address, 8) == original,
            "Version rejection invoked a patch operation");

    const std::vector<unsigned char> first_tag = {'Q', '0', '0', '0', 0};
    const uintptr_t retained_string = poq::intern_summon_scratch(memory, first_tag);
    for (unsigned int record = 0; record < 600; ++record) {
      char tag[8]{};
      std::snprintf(tag, sizeof(tag), "Q%03u", record);
      const std::vector<unsigned char> bytes(tag, tag + 5);
      const uintptr_t stored = poq::intern_summon_scratch(memory, bytes);
      require(poq::intern_summon_scratch(memory, bytes) == stored,
              "Repeated tag allocated a different scratch string");
    }
    require(memory.read(retained_string, 5) == first_tag, "Old scratch string was overwritten");

    memory.write_code(address, patch);
    poq::SummonSession rejected;
    bool invoked = false;
    require_failure(
        [&] {
          rejected.apply(memory, *base, module_name.c_str(), ranges, [&] {
            invoked = true;
            return std::string();
          });
        },
        "Mismatched original bytes were accepted");
    require(!invoked && memory.read(address, 4) == patch, "Rejected patch modified memory");
    memory.write_code(address, {original.begin(), original.begin() + 4});

    poq::SummonSession session;
    require_failure(
        [&] {
          session.apply(memory, *base, module_name.c_str(), ranges, [&]() -> std::string {
            memory.write_code(address, patch);
            memory.write(address + 4, patch);
            throw std::runtime_error("Injected failure after code and data writes");
          });
        },
        "Partial failure was reported as success");
    require(memory.read(address, 8) == original, "Partial failure did not roll back");

    session.apply(memory, *base, module_name.c_str(), ranges, [&] {
      memory.write_code(address, patch);
      memory.write(address + 4, patch);
      return std::string("applied");
    });
    require_failure(
        [&] {
          session.apply(memory, *base, module_name.c_str(), ranges, [&]() -> std::string {
            memory.write_u_int32(address + 4, 0x55555555);
            throw std::runtime_error("Rejected replacement summon configuration");
          });
        },
        "A failed refresh was reported as success");
    require(memory.read(address, 4) == patch && memory.read(address + 4, 4) == patch,
            "A failed refresh lost the previously working summon configuration");
    memory.write_u_int32(address + 4, 0x99999999);
    require_failure([&] { session.restore(memory, *base); },
                    "External modification was overwritten");
    require(memory.read_u_int32(address + 4) == 0x99999999, "Conflict changed external data");
    memory.write(address + 4, patch);
    session.restore(memory, *base);
    require(memory.read(address, 8) == original, "Cancellation did not restore both ranges");
    session.restore(memory, *base);
    require(memory.read(address, 8) == original, "Repeated cancellation was not idempotent");
    require(memory.read(retained_string, 5) == first_tag,
            "Cancellation invalidated retained scratch");
    std::puts("SummonRt: mismatch, rollback, conflict, cancellation and scratch reuse passed.");
    return 0;
  } catch (const std::exception& failure) {
    std::fprintf(stderr, "SummonRt failed: %s\n", failure.what());
    return 1;
  }
}
