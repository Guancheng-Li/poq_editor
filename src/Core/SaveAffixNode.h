#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace poq {

struct SaveAffixNode {
  int32_t id = 0;
  uint32_t active = 1;
  uint32_t color = 0;
  float a = 0.0f;
  float value = 0.0f;
  float c = 0.0f;
  uint32_t reserved14 = 0;
  uint32_t reserved20 = 0;
  uint32_t reserved28 = 0;

  bool operator==(const SaveAffixNode& other) const {
    return id == other.id && active == other.active && color == other.color && a == other.a &&
           value == other.value && c == other.c && reserved14 == other.reserved14 &&
           reserved20 == other.reserved20 && reserved28 == other.reserved28;
  }
  bool operator!=(const SaveAffixNode& other) const { return !(*this == other); }
};

namespace save_affix {

inline constexpr size_t kNodeSize = 44;
inline constexpr size_t kMarkerSize = 8;

// Callers validate the enclosing chain and the space available at each node.
bool has_marker(const uint8_t* record);
SaveAffixNode read_node(const uint8_t* record);
void patch_node(uint8_t* record, const SaveAffixNode& node);
void append_node(std::vector<uint8_t>& content, const SaveAffixNode& node);

}  // namespace save_affix
}  // namespace poq
