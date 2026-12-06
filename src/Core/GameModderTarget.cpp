#include <stdexcept>

#include "Core/GameModder.h"

namespace poq {

std::array<uint32_t, 3> GameModder::read_capture_record() {
  if (cur_item_addr_ == 0 || capture_serial_addr_ == 0) {
    return {};
  }
  for (unsigned int attempt = 0; attempt < 3; ++attempt) {
    const uint32_t sequence = mem_.read_u_int32(capture_serial_addr_);
    if ((sequence & 1u) != 0) {
      continue;
    }
    std::array<uint32_t, 3> record{};
    if (!mem_.read_buf(cur_item_addr_, record.data(), sizeof(record))) {
      throw std::runtime_error("无法读取道具事件记录, 请重新初始化");
    }
    if (record[2] == sequence && sequence == mem_.read_u_int32(capture_serial_addr_)) {
      return record;
    }
  }
  throw std::runtime_error("游戏正在切换物品, 请保持手持状态后重新读取");
}

GameModder::ItemTarget GameModder::capture_item_target() {
  if (!mem_.is_open() || !mem_.is_process_alive()) {
    throw std::runtime_error("游戏进程已退出, 请重新初始化");
  }
  const auto record = read_capture_record();
  const uintptr_t pointer = record[0];
  const auto base = static_cast<int64_t>(pointer) + config_.current().item_base_adjust;
  if (pointer < 0x10000 || base < 0x10000 || base > 0xffffffffLL - 0x500) {
    throw std::runtime_error("未记录到拿起的物品, 请先初始化, 再在游戏中拿起物品后读取");
  }
  ItemTarget target;
  target.base = static_cast<uintptr_t>(base);
  target.session = item_session_;
  target.capture_serial = record[2];
  target.position = record[1];
  // Object marker/id and the two string pointers remain stable across in-place edits.
  const std::array<uint32_t, 4> identity_offsets{0x1c, 0x20, 0x28, 0x2c};
  for (size_t field_index = 0; field_index < identity_offsets.size(); ++field_index) {
    target.identity[field_index] = mem_.read_u_int32(target.base + identity_offsets[field_index]);
  }
  const auto& capture = config_.current().hook.capture;
  if (capture && capture->type == "item_type") {
    const uint32_t marker = mem_.read_u_int32(target.base + capture->mark_offset);
    const uint32_t type = mem_.read_u_int32(target.base + capture->type_offset);
    if (marker != capture->mark_value || type < capture->type_min || type > capture->type_max) {
      throw std::runtime_error("捕获地址已不是有效物品, 请重新拿起并读取");
    }
  }
  if (config_.current().hook.position_offset > 0x4fc ||
      mem_.read_u_int32(target.base + config_.current().hook.position_offset) != target.position ||
      record != read_capture_record()) {
    throw std::runtime_error("读取期间物品发生变化, 请重新读取");
  }
  return target;
}

void GameModder::require_item_target(const ItemTarget& target) {
  if (target.session != item_session_) {
    throw std::runtime_error("物品属于上次初始化, 请重新读取属性");
  }
  const ItemTarget current = capture_item_target();
  if (current.base != target.base || current.capture_serial != target.capture_serial ||
      current.position != target.position || current.identity != target.identity) {
    throw std::runtime_error("手持物品已变化, 请先读取当前物品再保存");
  }
}

}  // namespace poq
