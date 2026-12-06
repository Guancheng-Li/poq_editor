#pragma once

#include <cstdint>
#include <optional>

#include "Core/GameModder.h"

namespace poq {

inline uintptr_t refresh_item_capture_state(GameModder& modder,
                                            std::optional<GameModder::ItemTarget>& loaded_target) {
  if (!modder.is_injected()) {
    loaded_target.reset();
    return 0;
  }
  if (loaded_target) {
    modder.require_item_target(*loaded_target);
  }
  const uintptr_t pointer = modder.get_item_pointer();
  if (pointer < 0x10000 || pointer == 0xffffffff) {
    loaded_target.reset();
    return 0;
  }
  return pointer;
}

}  // namespace poq
