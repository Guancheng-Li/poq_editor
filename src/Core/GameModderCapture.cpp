// Legacy memory-editor capture scheme -- DO NOT CHANGE without an explicit user request.
// This follows the original memory editor's dedicated SetInt("UI_Pos", value) CALL hook:
//   v1.30: EasyRPG116.dll + 0x44157; Steam: EasyRPG.dll + 0x4CB58.
// The user confirmed both versions work in-game on 2026-12-02. Preserve this design.
// Install during initialization, before pickup; Read consumes the existing record without
// clearing/rearming capture. Ordinary getters also run for hovered items and must not capture.
// Retain the native setter's ABI, record the object base/position/event sequence, and keep
// Save bound to the validated target. Other memory features must use their own event sources.
#include "Core/GameModderInternal.h"

namespace poq::modder_detail {

std::vector<unsigned char> build_item_capture_cave(uintptr_t allocation, uintptr_t setter_address) {
  const uintptr_t slot = allocation + kItemCaptureSlotOffset;
  const uintptr_t sequence = slot + 8;
  std::vector<unsigned char> code{0x9c, 0xf0, 0xff, 0x05};  // pushfd; lock inc [sequence]
  append_le32(code, static_cast<uint32_t>(sequence));
  code.push_back(0x9d);                 // popfd: the setter sees the caller's original flags
  code.insert(code.end(), {0x53, 0x56,  // push ebx; push esi
                           0x8b, 0xf1,  // mov esi, ecx: retain the object across the setter
                           0x8b, 0x5c, 0x24, 0x10,  // mov ebx, [esp+16]: new UI_Pos
                           0xff, 0x74, 0x24, 0x10,  // push [esp+16]: duplicate the value argument
                           0xff, 0x74, 0x24, 0x10,  // push [esp+16]: duplicate the name argument
                           0xe8});
  const uintptr_t next_instruction = allocation + kItemCaptureCodeOffset + code.size() + 4;
  append_le32(code, static_cast<uint32_t>(setter_address - next_instruction));

  // Publish after the real setter returns; retain its return value, flags, and volatile registers.
  code.insert(code.end(), {0x9c, 0x60});  // pushfd; pushad
  code.insert(code.end(), {0x89, 0x35});
  append_le32(code, static_cast<uint32_t>(slot));
  code.insert(code.end(), {0x89, 0x1d});  // mov [position], ebx
  append_le32(code, static_cast<uint32_t>(slot + 4));
  code.insert(code.end(), {0xf0, 0xff, 0x05});
  append_le32(code, static_cast<uint32_t>(sequence));
  code.insert(code.end(), {0x61, 0x9d, 0x5e, 0x5b, 0xc2, 0x08, 0x00});
  return code;
}

}  // namespace poq::modder_detail
