#pragma once
// GameModder 子模块共享小工具(注入/读写/词条池).

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace poq {
struct CaptureCfg;
}

namespace poq::modder_detail {

inline constexpr uint32_t kItemCaptureMagic = 0x504f5143;
inline constexpr uint32_t kItemCaptureVersion = 4;
inline constexpr size_t kItemCaptureAllocationSize = 0x400;
inline constexpr size_t kItemCaptureCodeOffset = 0x20;
inline constexpr size_t kItemCaptureSlotOffset = 0x300;

// Data at the slot: uint32 object, position, sequence. Odd sequences are unpublished events.
std::vector<unsigned char> build_item_capture_cave(uintptr_t allocation, uintptr_t setter_address);

std::string addr_hex8(uintptr_t addr);
std::string hex_bytes(const std::vector<unsigned char>& data);
void append_le32(std::vector<unsigned char>& v, uint32_t x);
void append_cmp_esi_imm(std::vector<unsigned char>& v, uint32_t off, int32_t imm);
std::string gbk_encode_one(uint32_t cp);
std::vector<uint32_t> utf8_to_codepoints(const std::string& s);

}  // namespace poq::modder_detail
