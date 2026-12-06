#include "Core/SaveAffixNode.h"

#include <cstring>

namespace poq::save_affix {
namespace {

constexpr uint32_t kInnerXor = 0xAAABACADu;
constexpr uint32_t kNodeMarker = 0x2Cu;
constexpr uint32_t kNodeSentinel = 0xFFFFFFFFu;

uint32_t read_word(const uint8_t* bytes) {
  return (static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8) |
          (static_cast<uint32_t>(bytes[2]) << 16) | (static_cast<uint32_t>(bytes[3]) << 24)) ^
         kInnerXor;
}

void write_word(uint8_t* bytes, uint32_t word) {
  const uint32_t encoded = word ^ kInnerXor;
  bytes[0] = static_cast<uint8_t>(encoded);
  bytes[1] = static_cast<uint8_t>(encoded >> 8);
  bytes[2] = static_cast<uint8_t>(encoded >> 16);
  bytes[3] = static_cast<uint8_t>(encoded >> 24);
}

float read_float(const uint8_t* bytes) {
  const uint32_t bits = read_word(bytes);
  float value = 0.0f;
  static_assert(sizeof(value) == sizeof(bits));
  std::memcpy(&value, &bits, sizeof(value));
  return value;
}

void write_float(uint8_t* bytes, float value) {
  uint32_t bits = 0;
  std::memcpy(&bits, &value, sizeof(bits));
  write_word(bytes, bits);
}

}  // namespace

bool has_marker(const uint8_t* record) {
  return read_word(record) == kNodeMarker && read_word(record + 4) == kNodeSentinel;
}

SaveAffixNode read_node(const uint8_t* record) {
  SaveAffixNode node;
  node.id = static_cast<int32_t>(read_word(record + 0x08));
  node.active = read_word(record + 0x0C);
  node.color = read_word(record + 0x10);
  node.reserved14 = read_word(record + 0x14);
  node.a = read_float(record + 0x18);
  node.value = read_float(record + 0x1C);
  node.reserved20 = read_word(record + 0x20);
  node.c = read_float(record + 0x24);
  node.reserved28 = read_word(record + 0x28);
  return node;
}

void patch_node(uint8_t* record, const SaveAffixNode& node) {
  write_word(record + 0x08, static_cast<uint32_t>(node.id));
  write_word(record + 0x0C, node.active);
  write_word(record + 0x10, node.color);
  write_word(record + 0x14, node.reserved14);
  write_float(record + 0x18, node.a);
  write_float(record + 0x1C, node.value);
  write_word(record + 0x20, node.reserved20);
  write_float(record + 0x24, node.c);
  write_word(record + 0x28, node.reserved28);
}

void append_node(std::vector<uint8_t>& content, const SaveAffixNode& node) {
  const size_t offset = content.size();
  content.resize(offset + kNodeSize);
  uint8_t* record = content.data() + offset;
  write_word(record, kNodeMarker);
  write_word(record + 4, kNodeSentinel);
  patch_node(record, node);
}

}  // namespace poq::save_affix
