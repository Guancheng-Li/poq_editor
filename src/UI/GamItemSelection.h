#pragma once

#include <algorithm>
#include <optional>

#include "Core/GamFile.h"

namespace poq {

inline std::optional<size_t> remember_gam_selection(const GamFile& file, int container_index,
                                                    int item_index) {
  if (container_index < 0 || static_cast<size_t>(container_index) >= file.containers.size() ||
      item_index < 0 || static_cast<size_t>(item_index) >= file.items.size()) {
    return std::nullopt;
  }
  const auto& container_items = file.containers[static_cast<size_t>(container_index)].item_idx;
  if (std::find(container_items.begin(), container_items.end(), item_index) ==
      container_items.end()) {
    return std::nullopt;
  }
  // Offsets identify existing records only while the layout is stable.
  if (std::any_of(file.items.begin(), file.items.end(), [](const GamItem& item) {
        return item.removed || item.is_new || (item.dirty && item.content.size() != item.len);
      })) {
    return std::nullopt;
  }
  return file.items[static_cast<size_t>(item_index)].pos;
}

inline int restore_gam_selection(const GamFile& published, const GamFile* reloaded,
                                 int container_index, std::optional<size_t> record_offset) {
  if (!record_offset || reloaded == nullptr || container_index < 0 ||
      static_cast<size_t>(container_index) >= reloaded->containers.size() ||
      reloaded->buf != published.buf) {
    return -1;
  }
  for (int item_index : reloaded->containers[static_cast<size_t>(container_index)].item_idx) {
    if (item_index >= 0 && static_cast<size_t>(item_index) < reloaded->items.size() &&
        reloaded->items[static_cast<size_t>(item_index)].pos == *record_offset) {
      return item_index;
    }
  }
  return -1;
}

}  // namespace poq
