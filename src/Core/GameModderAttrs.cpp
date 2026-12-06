// GameModder —— 词条链表读写 / 动态节点池。
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>

#include "Core/GameModder.h"
#include "Core/GameModderInternal.h"

namespace poq {

using modder_detail::addr_hex8;
using modder_detail::append_cmp_esi_imm;
using modder_detail::append_le32;
using modder_detail::gbk_encode_one;
using modder_detail::hex_bytes;
using modder_detail::utf8_to_codepoints;

namespace {

constexpr size_t maximum_chain_nodes = 512;

uintptr_t checked_node_address(uintptr_t base, uint32_t offset, uint32_t size) {
  constexpr uintptr_t maximum_address = 0xFFFFFFFEu;
  if (base < 0x10000 || base > maximum_address || size == 0 || size - 1 > maximum_address - base ||
      offset > maximum_address - base - (size - 1))
    throw std::runtime_error("Invalid attribute node address.");
  return base + offset;
}

void validate_attribute_layout(const AttrListCfg& config) {
  if (config.slot_size < 4 || config.slot_size > 0x1000 || config.head_offset > 0x1000)
    throw std::runtime_error("Invalid attribute slot size or head offset.");
  const uint32_t offsets[] = {config.next_offset,      config.prev_offset, config.sentinel_offset,
                              config.node_flag_offset, config.id_offset,   config.color_offset,
                              config.precent_offset,   config.value_offset};
  for (size_t index = 0; index < sizeof(offsets) / sizeof(offsets[0]); ++index) {
    if (offsets[index] > config.slot_size - 4)
      throw std::runtime_error("Attribute field falls outside its slot.");
    for (size_t previous = 0; previous < index; ++previous) {
      if (offsets[index] < offsets[previous] + 4 && offsets[previous] < offsets[index] + 4)
        throw std::runtime_error("Attribute fields overlap.");
    }
  }
}

uint32_t slot_dword(const std::vector<unsigned char>& slot, uint32_t offset) {
  uint32_t value = 0;
  std::memcpy(&value, slot.data() + offset, sizeof(value));
  return value;
}

float slot_float(const std::vector<unsigned char>& slot, uint32_t offset) {
  float value = 0;
  std::memcpy(&value, slot.data() + offset, sizeof(value));
  return value;
}

struct AttributeSnapshot {
  uint32_t head = 0;
  std::vector<uintptr_t> addresses;
  std::vector<std::vector<unsigned char>> slots;
};

AttributeSnapshot read_attribute_snapshot(ProcessMemory& memory, uintptr_t item_base,
                                          const AttrListCfg& config) {
  validate_attribute_layout(config);
  AttributeSnapshot snapshot;
  snapshot.head = memory.read_u_int32(checked_node_address(item_base, config.head_offset, 4));
  uintptr_t address = snapshot.head;
  const uint32_t required_bytes =
      std::max({config.next_offset, config.prev_offset, config.sentinel_offset,
                config.node_flag_offset, config.id_offset, config.color_offset,
                config.precent_offset, config.value_offset}) +
      4;
  while (address != 0 && address != 0xffffffffu) {
    if (snapshot.addresses.size() >= maximum_chain_nodes)
      throw std::runtime_error("Attribute chain exceeds 512 nodes.");
    checked_node_address(address, 0, required_bytes);
    if (std::find(snapshot.addresses.begin(), snapshot.addresses.end(), address) !=
        snapshot.addresses.end())
      throw std::runtime_error("Attribute chain contains a cycle.");
    auto slot = memory.read(address, static_cast<int>(required_bytes));
    if (slot.size() != required_bytes)
      throw std::runtime_error("Cannot read complete attribute node.");
    snapshot.addresses.push_back(address);
    address = slot_dword(slot, config.next_offset);
    snapshot.slots.push_back(std::move(slot));
  }
  return snapshot;
}

void require_unchanged_chain(ProcessMemory& memory, uintptr_t item_base, const AttrListCfg& config,
                             const AttributeSnapshot& snapshot) {
  if (memory.read_u_int32(checked_node_address(item_base, config.head_offset, 4)) != snapshot.head)
    throw std::runtime_error("Attribute chain head changed before writing.");
  for (size_t index = 0; index < snapshot.addresses.size(); ++index) {
    if (memory.read_u_int32(snapshot.addresses[index] + config.next_offset) !=
        slot_dword(snapshot.slots[index], config.next_offset))
      throw std::runtime_error("Attribute chain link changed before writing.");
  }
}

void validate_property(const ItemProperty& property) {
  if (property.active > 1 || property.precent > 1 || !std::isfinite(property.value))
    throw std::runtime_error("Attribute property is outside its supported range.");
}

}  // namespace

std::vector<uintptr_t> GameModder::read_node_addrs(uintptr_t item_base) {
  const AttrListCfg& cfg = config_.current().attr_list;
  auto snapshot = read_attribute_snapshot(mem_, item_base, cfg);
  require_unchanged_chain(mem_, item_base, cfg, snapshot);
  return snapshot.addresses;
}

std::vector<ItemProperty> GameModder::read_attributes(uintptr_t item_base) {
  const AttrListCfg& cfg = config_.current().attr_list;
  std::vector<ItemProperty> result;
  const auto snapshot = read_attribute_snapshot(mem_, item_base, cfg);
  for (size_t index = 0; index < snapshot.addresses.size(); ++index) {
    const auto& slot = snapshot.slots[index];
    const float percent = slot_float(slot, cfg.precent_offset);
    const float value = slot_float(slot, cfg.value_offset);
    if (!std::isfinite(percent) || !std::isfinite(value))
      throw std::runtime_error("Attribute node contains a nonfinite value.");
    result.emplace_back(snapshot.addresses[index], slot_dword(slot, cfg.id_offset),
                        slot_dword(slot, cfg.color_offset),
                        slot_dword(slot, cfg.node_flag_offset) ? 1u : 0u, percent != 0.0f ? 1u : 0u,
                        value);
  }
  require_unchanged_chain(mem_, item_base, cfg, snapshot);
  return result;
}

// ============================================================================
// 非固定属性:写(改字段值 + 需要时用静态节点池追加)
// ============================================================================

std::pair<int, int> GameModder::write_attributes(uintptr_t item_base,
                                                 const std::vector<ItemProperty>& props) {
  const AttrListCfg& cfg = config_.current().attr_list;
  validate_attribute_layout(cfg);
  if (props.size() > maximum_chain_nodes)
    throw std::runtime_error("Replacement attribute chain exceeds 512 nodes.");
  for (const auto& property : props) validate_property(property);
  const auto snapshot = read_attribute_snapshot(mem_, item_base, cfg);
  const auto& existing = snapshot.addresses;
  require_unchanged_chain(mem_, item_base, cfg, snapshot);
  int k = static_cast<int>(existing.size());
  int m = static_cast<int>(props.size());
  int written = 0;

  // 1) 写前 min(m,k) 行到现有节点(并自愈:哨兵/标志)。
  //    prev 不写:web.ct 模板实证游戏原生链表 prev 全为 0,保持游戏自己写的值。
  int minmk = std::min(m, k);
  for (int i = 0; i < minmk; ++i) {
    write_node(existing[static_cast<size_t>(i)], props[static_cast<size_t>(i)]);
    normalize_node(existing[static_cast<size_t>(i)]);
    ++written;
  }

  // 2) 行数 < 节点数:真正从链表移除多余节点(新末尾 next=0;空列表则 head=0)
  if (m < k) {
    if (m > 0) {
      mem_.write_u_int32(existing[static_cast<size_t>(m - 1)] + cfg.next_offset, 0);
    } else {
      mem_.write_u_int32(item_base + cfg.head_offset, 0);
    }
    // Detached nodes may still be referenced by other live items. Retain their data.
  }

  // 3) 需要新增:静态节点池追加到链表尾部
  int need = m - k;
  if (need <= 0) return {written, 0};
  std::set<uintptr_t> used(existing.begin(), existing.end());
  uintptr_t tail = k > 0 ? existing[static_cast<size_t>(k - 1)] : 0;
  int added = 0;
  for (int i = k; i < m; ++i) {
    uintptr_t addr = find_free_static_node(used);
    if (addr == 0) continue;  // 池满/找不到空闲槽:跳过该行,不强行写
    used.insert(addr);
    write_node(addr, props[static_cast<size_t>(i)]);
    mem_.write_u_int32(addr + cfg.next_offset, 0);
    // 初始化新节点的链表/哨兵字段(web.ct 模板布局):
    //   prev(0x04)=0(原生链表 prev 全 0);sentinel(0x08)=0xFFFFFFFF。
    //   node_flag(0x10) 由 write_node 按 p.active 写入,勿在此强制为 1。
    mem_.write_u_int32(addr + cfg.prev_offset, 0);
    mem_.write_u_int32(addr + cfg.sentinel_offset, 0xFFFFFFFF);
    // 目标进程是 32 位, 指针按低 32 位存入(显式截断, 避免 C4244 隐式窄化告警)
    const auto addr32 = static_cast<unsigned int>(addr);
    const uintptr_t link_address = tail ? tail + cfg.next_offset : item_base + cfg.head_offset;
    const uint32_t link = mem_.read_u_int32(link_address);
    if (link != 0 && link != 0xffffffffu)
      throw std::runtime_error("Attribute chain changed before linking.");
    try {
      mem_.write_u_int32(link_address, addr32);
    } catch (...) {
      // A failed remote write can still have changed bytes. Retain possibly reachable storage.
      pool_published_ = true;
      throw;
    }
    pool_published_ = true;
    tail = addr;
    ++added;
  }
  return {written + added, need - added};
}

std::pair<uintptr_t, uint32_t> GameModder::pool_cfg() {
  // 返回当前节点池的 (base, size)。池 = 编辑器自管理的 VirtualAllocEx 动态分配
  // (对齐 web.ct):游戏不认识这块内存、不会 free,地址每次运行时分配总是有效。
  // 分配失败返回 (0,0),调用方跳过新增。首次需要时惰性分配一次,之后复用。
  const AttrListCfg& cfg = config_.current().attr_list;
  validate_attribute_layout(cfg);
  if (!pool_base_ && mem_.is_open()) {
    // 动态池:保证 128 槽(slot_size 0x40 → 0x2000,够一把 50 条词条的武器 + 余量)
    uint32_t slots = 128;
    uint32_t size = slots * cfg.slot_size;
    uintptr_t base = 0;
    try {
      base = mem_.alloc(size);
    } catch (...) {
      return {0, 0};
    }
    try {
      checked_node_address(base, 0, size);
      mem_.write(base, std::vector<unsigned char>(size, 0));
    } catch (...) {
      if (base) {
        try {
          mem_.free(base);
        } catch (...) {
          // This allocation was never published and cannot be reached by an item.
        }
      }
      throw;
    }
    if (base) {
      pool_base_ = base;
      pool_size_ = size;
      pool_published_ = false;
    }
  }
  return {pool_base_, pool_size_};
}

bool GameModder::is_pool_node(uintptr_t addr) {
  return pool_base_ && addr >= pool_base_ && addr - pool_base_ < pool_size_;
}

bool GameModder::reset_pool() {
  if (pool_published_) {
    // Published storage belongs to the process lifetime. Allocate a fresh pool lazily.
    pool_base_ = 0;
    pool_size_ = 0;
    pool_published_ = false;
    return true;
  }
  if (!pool_base_) return false;
  try {
    mem_.write(pool_base_, std::vector<unsigned char>(pool_size_, 0));
  } catch (...) {
    return false;
  }
  return true;
}

uintptr_t GameModder::find_free_static_node(const std::set<uintptr_t>& used) {
  // 在节点池里找一块全 0 的 slot_size 槽(最高地址优先,对齐槽网格)。
  // 槽网格对齐 = base % slot_size,保证我们的槽互不错位。全 0 要求自然避开已用节点,
  // 绝不写非零字节。找不到返回 0。
  const AttrListCfg& cfg = config_.current().attr_list;
  validate_attribute_layout(cfg);
  uint32_t size = cfg.slot_size;
  auto pc = pool_cfg();
  if (!pc.first) return 0;
  checked_node_address(pc.first, 0, pc.second);
  if (pc.second < size || pc.second % size != 0)
    throw std::runtime_error("Attribute pool does not match the configured slot size.");
  for (uint32_t slot_index = pc.second / size; slot_index > 0; --slot_index) {
    const uintptr_t addr = pc.first + static_cast<uintptr_t>(slot_index - 1) * size;
    bool ok = true;
    for (uintptr_t u : used) {
      if (addr < u + size && u < addr + size) {
        ok = false;  // 与已用节点重叠
        break;
      }
    }
    if (ok) {
      const auto data = mem_.read(addr, static_cast<int>(size));
      if (data.size() != size)
        throw std::runtime_error("Cannot inspect complete attribute pool slot.");
      const bool all_zero =
          std::all_of(data.begin(), data.end(), [](unsigned char byte) { return byte == 0; });
      if (all_zero) return addr;
    }
  }
  return 0;
}

void GameModder::write_node(uintptr_t addr, const ItemProperty& p) {
  // 写节点字段值。id/color/active 为 DWORD,precent/value 为 Float(对齐 CT)。
  const AttrListCfg& cfg = config_.current().attr_list;
  validate_attribute_layout(cfg);
  validate_property(p);
  checked_node_address(addr, 0, cfg.slot_size);
  mem_.write_u_int32(addr + cfg.id_offset, p.attr_id);
  mem_.write_u_int32(addr + cfg.color_offset, p.color);
  mem_.write_u_int32(addr + cfg.node_flag_offset, p.active ? 1u : 0u);  // 隐藏/激活
  // precent 在 CT 中是 Float:写 1.0/0.0,而非 uint32 1(否则游戏按 float 读得到非零垃圾值)
  mem_.write_float(addr + cfg.precent_offset, p.precent ? 1.0f : 0.0f);
  mem_.write_float(addr + cfg.value_offset, p.value);
}

void GameModder::normalize_node(uintptr_t addr) {
  // 自愈:确保 sentinel(0x08)=0xFFFFFFFF(游戏据此判定节点有效)。
  // 注意:node_flag(0x10) 是"隐藏/激活"状态位(0=隐藏/未激活->存档成 [H..],1=激活->[C..]),
  // 实测泰阿剑隐藏会心一击 flag=0 / 龙渊剑激活 flag=1。绝不能写死为 1,否则保存会把
  // 未激活的隐藏词条全部激活。此函数只修 sentinel,不动 flag。
  const AttrListCfg& cfg = config_.current().attr_list;
  validate_attribute_layout(cfg);
  checked_node_address(addr, 0, cfg.slot_size);
  if (mem_.read_u_int32(addr + cfg.sentinel_offset) != 0xFFFFFFFF)
    mem_.write_u_int32(addr + cfg.sentinel_offset, 0xFFFFFFFF);
}
}  // namespace poq
