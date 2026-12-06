// Offline capture regression transport. Link ONLY with GmCmdCapture.cpp and
// GmCmdUtil.cpp, never with Native/ProcessMemory.cpp or GmCmdRemote.cpp.
#include <algorithm>
#include <cstdio>
#include <functional>
#include <stdexcept>
#include <utility>

#include "Core/GmCmdInternal.h"

namespace {

constexpr uintptr_t kRegionBase = 0x100000;
std::vector<unsigned char> memory_bytes(0x10000, 0);
std::function<void()> dispatch_action;
poq::gm_cmd::detail::DispatchResult dispatch_result;
int dispatch_count = 0;
int read_count = 0;
bool fail_after_dispatch = false;
int checks = 0;

void put_text(size_t offset, const std::string& text) {
  const std::string encoded = poq::gm_cmd::detail::utf8_to_gbk(text);
  if (offset + encoded.size() + 1 >= memory_bytes.size()) {
    throw std::runtime_error("synthetic fixture overflow");
  }
  std::copy(encoded.begin(), encoded.end(), memory_bytes.begin() + static_cast<ptrdiff_t>(offset));
  memory_bytes[offset + encoded.size()] = 0;
}

void reset_fixture() {
  std::fill(memory_bytes.begin(), memory_bytes.end(), static_cast<unsigned char>(0));
  dispatch_action = [] {};
  dispatch_result = {};
  dispatch_result.value = 1;
  dispatch_count = 0;
  read_count = 0;
  fail_after_dispatch = false;
}

void require(bool condition, const char* description) {
  ++checks;
  if (!condition) {
    throw std::runtime_error(description);
  }
}

std::string object_head(unsigned int count) {
  return std::string(u8"\u8fd9\u91cc") + poq::gm_cmd::detail::kMarkObjs + ": (" +
         std::to_string(count) + ")";
}

std::string look_block(const char* name) {
  return std::string("AA (ROOM:1)\n") + object_head(1) + "\n" + name + " (guard)";
}

}  // namespace

// These intentionally synthetic method definitions keep every test offline.
namespace poq {
ProcessMemory::~ProcessMemory() = default;
std::vector<ProcessInfo> ProcessMemory::enumerate_processes(const std::string&) {
  return {};
}
std::vector<RegionInfo> ProcessMemory::enumerate_regions() {
  return {{kRegionBase, memory_bytes.size()}};
}
std::vector<unsigned char> ProcessMemory::read(uintptr_t address, int length) {
  ++read_count;
  if ((fail_after_dispatch && dispatch_count != 0) || address < kRegionBase || length < 0 ||
      address - kRegionBase + static_cast<size_t>(length) > memory_bytes.size()) {
    throw std::runtime_error("synthetic unreadable memory");
  }
  const auto begin = memory_bytes.begin() + static_cast<ptrdiff_t>(address - kRegionBase);
  return {begin, begin + length};
}
}  // namespace poq

namespace poq::gm_cmd::detail {
DispatchResult send_command(Ctx&, const std::string&, const std::string&) {
  ++dispatch_count;
  dispatch_action();
  return dispatch_result;
}
}  // namespace poq::gm_cmd::detail

int main() {
  using namespace poq::gm_cmd;
  try {
    const CommandTarget first_target{111, 123456, 0x10000000, "EasyRPG116.dll"};
    require(first_target.matches(first_target), "a burst retains its original connected target");
    require(!first_target.matches({112, 123456, 0x10000000, "EasyRPG116.dll"}) &&
                !first_target.matches({111, 123457, 0x10000000, "EasyRPG116.dll"}) &&
                !first_target.matches({111, 123456, 0x11000000, "EasyRPG116.dll"}) &&
                !first_target.matches({111, 123456, 0x10000000, "EasyRPG.dll"}),
            "remaining burst commands reject a changed process lifetime, module or version");
    poq::ProcessMemory memory;
    GmVersion version;
    Ctx context{memory, 0, 0, 0, &version};
    auto capture = [&](const char* kind = "look") {
      return detail::capture_fresh_output(context, kind);
    };

    reset_fixture();
    put_text(0x8000, look_block("OldGuard"));
    require(capture().status == CaptureStatus::NoFreshOutput, "old complete look must be rejected");

    reset_fixture();
    put_text(0x8000, look_block("OldGuard"));
    dispatch_action = [] { put_text(0x8000, look_block("NewGuard")); };
    auto result = capture();
    require(result.dispatched && dispatch_count == 1 && result.status == CaptureStatus::Complete &&
                result.text.find("NewGuard") != std::string::npos,
            "same-address text changes must be fresh");

    reset_fixture();
    put_text(0x8000, look_block("OldGuard"));
    dispatch_action = [] { put_text(0x100, look_block("NewGuard")); };
    result = capture();
    require(result.status == CaptureStatus::Complete &&
                result.text.find("OldGuard") == std::string::npos,
            "new lower-address output must win over unchanged higher-address output");

    reset_fixture();
    dispatch_action = [] { put_text(0x100, object_head(2) + "\nGuard (guard)"); };
    result = capture();
    require(result.status == CaptureStatus::Partial && !result.text.empty() &&
                !result.diagnostic.empty(),
            "count mismatch must retain diagnostic partial text without claiming completion");
    require(detail::look_stats_complete(object_head(0)), "zero objects is a complete count");

    reset_fixture();
    dispatch_action = [] {
      put_text(0x100, look_block("FirstGuard"));
      put_text(0x400, look_block("SecondGuard"));
    };
    require(capture().status == CaptureStatus::Partial,
            "different fresh candidates cannot be ranked by address or length");

    reset_fixture();
    dispatch_result.failed = true;
    result = capture();
    require(result.status == CaptureStatus::DispatchFailed && read_count == 1,
            "failed dispatch must be explicit and skip result scan");
    reset_fixture();
    dispatch_result.timed_out = true;
    require(capture().status == CaptureStatus::TimedOut && read_count == 1,
            "timeout must be explicit and skip result scan");
    reset_fixture();
    dispatch_result.value = -1;
    require(capture().status == CaptureStatus::Rejected && read_count == 1,
            "command rejection must be distinct from no output");

    reset_fixture();
    dispatch_action = [] { put_text(0x100, look_block("NewGuard")); };
    fail_after_dispatch = true;
    result = capture();
    require(result.status == CaptureStatus::Partial, "lost scan coverage cannot claim completion");
    require(result.dispatched,
            "failure to read output does not hide that the command already executed");

    version.is_steam = false;
    reset_fixture();
    put_text(0x100, "AA (ROOM:1)");
    put_text(0x400, "OldGuard (guard)");
    dispatch_action = [] { put_text(0x200, object_head(1)); };
    result = capture();
    require(result.status == CaptureStatus::Partial &&
                result.text.find("OldGuard") == std::string::npos,
            "fresh 1.30 header must never incorporate unchanged old scene or entries");

    reset_fixture();
    dispatch_action = [] {
      put_text(0x100, "AA (ROOM:1)");
      put_text(0x200, object_head(1));
      put_text(0x400, "NewGuard (guard)");
    };
    require(capture().status == CaptureStatus::Complete,
            "fresh 1.30 scene/header/entries must assemble");

    version.is_steam = true;
    reset_fixture();
    const std::string exit_text = std::string(detail::kMarkExits) + ":\nnorth : Gate<1>";
    put_text(0x8000, exit_text);
    require(capture("dir").status == CaptureStatus::NoFreshOutput, "old dir must be rejected");
    dispatch_action = [&exit_text] { put_text(0x100, exit_text); };
    require(capture("dir").status == CaptureStatus::Complete,
            "new dir at lower address must be accepted");

    reset_fixture();
    dispatch_action = [] { put_text(0x100, std::string(detail::kMarkExits) + ":"); };
    require(capture("dir").status == CaptureStatus::Partial,
            "fresh dir header alone must not masquerade as complete output");

    reset_fixture();
    put_text(0x8000, "OldGuard(guard) : /npc/guard(16777217)");
    require(capture("objlist").status == CaptureStatus::NoFreshOutput,
            "old objlist entries must be rejected");

    reset_fixture();
    dispatch_action = [] { put_text(0x100, "Guard(guard) : /npc/guard(16777217)"); };
    result = capture("objlist");
    require(
        result.status == CaptureStatus::Partial && result.text.find("Guard") != std::string::npos,
        "objlist subset without verified total must be explicit partial output");

    std::printf("GmCmdRt: %d checks passed (synthetic memory only)\n", checks);
    return 0;
  } catch (const std::exception& error) {
    std::fprintf(stderr, "GmCmdRt failed: %s\n", error.what());
    return 1;
  }
}
