// Prepare the complete UI_Pos wrapper before redirecting the native setter CALL.
#include <windows.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <stdexcept>

#include "Core/GameModder.h"
#include "Core/GameModderInternal.h"

namespace poq {

using modder_detail::append_le32;
using modder_detail::hex_bytes;

void GameModder::initialize(unsigned int pid) {
  if (mem_.is_open() && !mem_.is_process_alive()) {
    mem_.close();
    reset_state();
  }
  if (pid_ != 0 && pid_ != pid && mem_.is_open()) {
    const auto result = close();
    if (!result.hook_restored || (!result.cave_freed && !result.cave_retained)) {
      throw std::runtime_error("Cannot switch processes before restoring the previous item hook: " +
                               result.error);
    }
  } else if (pid_ != pid) {
    reset_state();
  }
  if (!mem_.is_open() && !mem_.open(pid, ProcessMemory::kProcessAllAccess)) {
    throw std::runtime_error(
        "OpenProcess failed; run the editor as administrator and refresh the process list.");
  }
  pid_ = pid;
  ++item_session_;
}

void GameModder::begin_item_capture() {
  if (!mem_.is_open() || !mem_.is_process_alive()) {
    throw std::runtime_error("Initialize the game process before preparing item capture.");
  }
  const auto& hook = config_.current().hook;
  const auto module_base = ProcessMemory::find_module_base(pid_, hook.module);
  if (!module_base) {
    throw std::runtime_error("Item capture module not found: " + hook.module);
  }
  const uintptr_t requested_hook = *module_base + hook.offset;
  if (is_injected() && hook_addr_ != requested_hook) {
    throw std::runtime_error("Item hook configuration changed; reconnect before reading an item.");
  }
  hook_addr_ = requested_hook;
  // Preserve the legacy-editor scheme: Read may reuse this hook, but must not clear/rearm its slot.
  if (pid_ == ::GetCurrentProcessId()) {
    ensure_injection();  // The isolated x86 regression executes capture in its own process.
  } else {
    mem_.run_while_suspended([&] { ensure_injection(); });
  }
}

void GameModder::ensure_injection() {
  const auto& hook = config_.current().hook;
  const uintptr_t module_base = hook_addr_ - hook.offset;
  const uint32_t pe_offset = mem_.read_u_int32(module_base + 0x3c);
  if (pe_offset > 0x100000 || mem_.read_word(module_base) != 0x5a4d ||
      mem_.read_word(module_base + pe_offset + 24) != 0x10b) {
    throw std::runtime_error("The item event hook requires a 32-bit game module.");
  }
  const uintptr_t setter_address = module_base + hook.setter_offset;
  const uintptr_t position_name = module_base + hook.position_name_offset;
  const std::vector<unsigned char> expected_name{'U', 'I', '_', 'P', 'o', 's', 0};
  std::vector<unsigned char> expected_push{0x68};
  append_le32(expected_push, static_cast<uint32_t>(position_name));
  if (hook.offset < 5 || mem_.read(position_name, 7) != expected_name ||
      mem_.read(hook_addr_ - 5, 5) != expected_push) {
    throw std::runtime_error(
        "The item hook is not the verified UI_Pos call for this game version.");
  }
  std::vector<unsigned char> original_call{0xe8};
  append_le32(original_call, static_cast<uint32_t>(setter_address - hook_addr_ - 5));
  const auto current_call = mem_.read(hook_addr_, 5);
  if (current_call != original_call) {
    uint32_t relative = 0;
    std::memcpy(&relative, current_call.data() + 1, sizeof(relative));
    const uintptr_t cave_address = (hook_addr_ + 5 + relative) & 0xffffffffULL;
    if (current_call[0] == 0xe8 && cave_address >= modder_detail::kItemCaptureCodeOffset) {
      const uintptr_t allocation = cave_address - modder_detail::kItemCaptureCodeOffset;
      std::array<uint32_t, 2> signature{};
      if (mem_.read_buf(allocation, signature.data(), sizeof(signature)) &&
          signature[0] == modder_detail::kItemCaptureMagic &&
          signature[1] == modder_detail::kItemCaptureVersion) {
        const auto expected = modder_detail::build_item_capture_cave(allocation, setter_address);
        if (mem_.read(allocation + 8, 5) == original_call &&
            mem_.read(cave_address, static_cast<int>(expected.size())) == expected) {
          alloc_base_ = allocation;
          orig_bytes_ = original_call;
          cur_item_addr_ = allocation + modder_detail::kItemCaptureSlotOffset;
          capture_serial_addr_ = cur_item_addr_ + 8;
          return;
        }
      }
    }
    throw std::runtime_error("The UI_Pos call was modified by other code: " +
                             hex_bytes(current_call) + ". Restart the game before initializing.");
  }

  const uintptr_t allocation = mem_.alloc(modder_detail::kItemCaptureAllocationSize, hook_addr_);
  bool call_write_attempted = false;
  try {
    const auto cave = modder_detail::build_item_capture_cave(allocation, setter_address);
    mem_.write(allocation, std::vector<unsigned char>(modder_detail::kItemCaptureAllocationSize));
    mem_.write_u_int32(allocation, modder_detail::kItemCaptureMagic);
    mem_.write_u_int32(allocation + 4, modder_detail::kItemCaptureVersion);
    mem_.write(allocation + 8, original_call);
    const uintptr_t cave_address = allocation + modder_detail::kItemCaptureCodeOffset;
    mem_.write_code(cave_address, cave);
    if (mem_.read(cave_address, static_cast<int>(cave.size())) != cave) {
      throw std::runtime_error("Cannot verify the item event wrapper.");
    }
    std::vector<unsigned char> replacement_call{0xe8};
    append_le32(replacement_call, static_cast<uint32_t>(cave_address - hook_addr_ - 5));
    call_write_attempted = true;
    mem_.write_code(hook_addr_, replacement_call);
    if (mem_.read(hook_addr_, 5) != replacement_call) {
      throw std::runtime_error("Cannot verify the redirected item event CALL.");
    }
  } catch (...) {
    bool restored = !call_write_attempted;
    if (call_write_attempted) {
      try {
        mem_.write_code(hook_addr_, original_call);
        restored = mem_.read(hook_addr_, 5) == original_call;
      } catch (...) {
      }
    }
    if (restored) {
      mem_.free(allocation);
    } else {
      // Never free code while the game's CALL might still point at it.
      alloc_base_ = allocation;
      orig_bytes_ = original_call;
    }
    throw;
  }
  alloc_base_ = allocation;
  orig_bytes_ = original_call;
  cur_item_addr_ = allocation + modder_detail::kItemCaptureSlotOffset;
  capture_serial_addr_ = cur_item_addr_ + 8;
}

}  // namespace poq
