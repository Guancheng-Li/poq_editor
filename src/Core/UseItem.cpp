#include "Core/UseItem.h"

#include <map>

#include "Core/SaveAffixNode.h"

namespace poq {

namespace {

constexpr uint32_t kInnerXor = 0xAAABACADu;
constexpr uint32_t kSlotFieldA = 0x120;  // 格位号, 以此为准
// 旧样本里 0x124 恒等于格位号, 但游戏会给刚用过/刚移动的物品写 -1/-2, 只作提示。
constexpr uint32_t kSlotFieldB = 0x124;
constexpr uint32_t kSlotCount = 40;  // 0..23 背包 / 24..29 快捷 / 30..39 装备

void append_word(std::vector<uint8_t>& out, uint32_t value) {
  const uint32_t encoded = value ^ kInnerXor;
  out.push_back(static_cast<uint8_t>(encoded & 0xff));
  out.push_back(static_cast<uint8_t>((encoded >> 8) & 0xff));
  out.push_back(static_cast<uint8_t>((encoded >> 16) & 0xff));
  out.push_back(static_cast<uint8_t>((encoded >> 24) & 0xff));
}

// .use 文件内固定字段偏移(相对物品自己的 A)。
const std::map<std::string, uint32_t>& use_field_offsets() {
  static const std::map<std::string, uint32_t> kOffsets = {
      {"道具等级", 0x0c},  {"是否鉴定", 0xe0},  {"耐久度", 0x30},    {"耐久度上限", 0x34},
      {"基准价格", 0xcc},  {"重量", 0xd0},      {"类型", 0xd4},      {"孔数", 0xfc},
      {"等级需求", 0x128}, {"力量需求", 0x12c}, {"敏捷需求", 0x130}, {"体质需求", 0x134},
      {"五行", 0x140},     {"弓箭数量", 0x370},
  };
  return kOffsets;
}

// 解析词条区布局: base = 首个节点起点, count = 链长。
bool affix_layout(const UseNode& item, size_t* base, size_t* count, std::string& err) {
  const size_t size = item.payload.size();
  if (size < 8) {
    err = "物品 payload 过短";
    return false;
  }
  uint32_t tail = 0;
  if (!UseFile::read_inner_dword(item, size - 4, &tail) || tail != size) {
    err = "词条区尾部长度不符";
    return false;
  }
  size_t first = size - 4;
  size_t chain = 0;
  while (first >= save_affix::kNodeSize) {
    const size_t candidate = first - save_affix::kNodeSize;
    if (!save_affix::has_marker(item.payload.data() + candidate)) {
      break;
    }
    first = candidate;
    ++chain;
  }
  uint32_t declared = 0;
  if (chain == 0) {
    if (!UseFile::read_inner_dword(item, size - 8, &declared) || declared != 0) {
      err = "词条节点链无法识别";
      return false;
    }
    // 没有节点时把 base 指向尾部长度字段, 这样 write_affixes 的 base-4
    // 正好是节点数 dword, 前缀不会被多切/少切 4 字节。
    *base = size - 4;
    *count = 0;
    return true;
  }
  if (first < 4 || !UseFile::read_inner_dword(item, first - 4, &declared)) {
    err = "词条节点数越界";
    return false;
  }
  if (declared != chain) {
    err = "词条节点数与链长不符";
    return false;
  }
  *base = first;
  *count = chain;
  return true;
}

}  // namespace

const std::vector<BasicFieldCfg>& UseItem::field_defs() {
  static const std::vector<BasicFieldCfg> defs = [] {
    std::vector<BasicFieldCfg> fields;
    for (const BasicFieldCfg& base : OffsetsConfig::default_mode().basic_fields) {
      if (base.label == "道具ID") continue;  // .use 没有确认的通用位置, 不显示
      BasicFieldCfg field = base;
      const auto it = use_field_offsets().find(field.label);
      if (it != use_field_offsets().end()) field.offset = it->second;
      fields.push_back(field);
    }
    return fields;
  }();
  return defs;
}

bool UseItem::list_items(const UseScene& scene, int member_index, std::vector<UseItemEntry>* out,
                         std::vector<std::string>* warnings) {
  if (!out) return false;
  out->clear();
  if (warnings) warnings->clear();
  if (member_index < 0 || static_cast<size_t>(member_index) >= scene.members.size()) return false;
  const UseNode* member =
      UseFile::node_at(scene, scene.members[static_cast<size_t>(member_index)].path);
  if (!member || member->group_counts.empty()) return false;

  int occurrence_by_slot[kSlotCount] = {0};
  const size_t item_count = member->group_counts[0];
  for (size_t i = 0; i < item_count && i < member->children.size(); ++i) {
    const UseNode& child = member->children[i];
    if (child.kind != 101) continue;
    uint32_t slot_a = 0;
    uint32_t slot_b = 0;
    if (!UseFile::read_inner_dword(child, child.a + kSlotFieldA, &slot_a) ||
        !UseFile::read_inner_dword(child, child.a + kSlotFieldB, &slot_b)) {
      if (warnings) warnings->push_back(child.name + "(" + child.alias + "): 格位字段越界");
      continue;
    }
    if (slot_a != slot_b) {
      // A+0x124 在样本里长期等于格位号, 但游戏对"刚用过/刚移动过"的物品会写
      // -1/-2(实测: 快捷栏的龙血树脂 26/-2、背包里的寒冰箭 0/-1)。格位以
      // A+0x120 为准, 0x124 不一致只提示, 不能因此把物品从下拉里藏掉。
      if (warnings)
        warnings->push_back(child.name + "(" + child.alias + "): 0x124 与格位不一致(" +
                            std::to_string(slot_a) + "/" + std::to_string(slot_b) + ")");
    }
    if (slot_a >= kSlotCount) {
      // 200~239 等其他位置(仓库/旧记录)以及异常编号: 不进入本次下拉。
      if ((slot_a < 200 || slot_a > 239) && warnings)
        warnings->push_back(child.name + "(" + child.alias + "): 格位号超出范围(" +
                            std::to_string(slot_a) + ")");
      continue;
    }
    UseItemEntry entry;
    entry.member_index = member_index;
    entry.child_index = static_cast<int>(i);
    entry.slot = slot_a;
    entry.occurrence = occurrence_by_slot[slot_a]++;
    entry.name = child.name;
    entry.alias = child.alias;
    for (const BasicFieldCfg& def : field_defs()) {
      if (def.label != "类型") continue;
      int32_t type = 0;
      if (read_field(child, def, &type)) entry.type = type;
      break;
    }
    out->push_back(entry);
  }
  for (UseItemEntry& entry : *out) entry.stack_count = occurrence_by_slot[entry.slot];
  return true;
}

bool UseItem::read_field(const UseNode& item, const BasicFieldCfg& def, int32_t* out) {
  if (!out || def.type == "string_ptr") return false;
  uint32_t value = 0;
  if (!UseFile::read_inner_dword(item, item.a + def.offset, &value)) return false;
  *out = static_cast<int32_t>(value);
  return true;
}

bool UseItem::write_field(UseNode& item, const BasicFieldCfg& def, int32_t value) {
  if (def.type == "string_ptr") return false;
  return UseFile::write_inner_dword(item, item.a + def.offset, static_cast<uint32_t>(value));
}

bool UseItem::set_name(UseNode& item, const std::string& utf8_name) {
  if (utf8_name.empty()) return false;
  if (!UseFile::write_inner_string(item, item.name_off, utf8_name)) return false;
  UseFile::sync_item_lengths(item);
  return true;
}

bool UseItem::set_alias(UseNode& item, const std::string& alias) {
  if (alias.empty()) return false;
  if (!UseFile::write_inner_string(item, item.alias_off, alias)) return false;
  UseFile::sync_item_lengths(item);
  return true;
}

bool UseItem::read_affixes(const UseNode& item, std::vector<UseAffixNode>* out, std::string& err) {
  if (!out) return false;
  out->clear();
  size_t base = 0;
  size_t count = 0;
  if (!affix_layout(item, &base, &count, err)) return false;
  out->reserve(count);
  for (size_t node_index = 0; node_index < count; ++node_index) {
    const size_t offset = base + save_affix::kNodeSize * node_index;
    out->push_back(save_affix::read_node(item.payload.data() + offset));
  }
  return true;
}

bool UseItem::write_affixes(UseNode& item, const std::vector<UseAffixNode>& nodes,
                            std::string& err) {
  size_t base = 0;
  size_t old_count = 0;
  if (!affix_layout(item, &base, &old_count, err)) return false;
  const size_t prefix_len = base - 4;  // 节点数 dword 之前的内容原样保留
  std::vector<uint8_t> payload;
  payload.reserve(prefix_len + 8 + save_affix::kNodeSize * nodes.size());
  payload.insert(payload.end(), item.payload.begin(),
                 item.payload.begin() + static_cast<ptrdiff_t>(prefix_len));
  append_word(payload, static_cast<uint32_t>(nodes.size()));
  for (const UseAffixNode& node : nodes) {
    save_affix::append_node(payload, node);
  }
  append_word(payload, static_cast<uint32_t>(payload.size() + 4));
  item.payload = std::move(payload);
  UseFile::sync_item_lengths(item);
  return true;
}

bool UseItem::patch_affix(UseNode& item, size_t node_index, const UseAffixNode& node) {
  size_t base = 0;
  size_t count = 0;
  std::string err;
  if (!affix_layout(item, &base, &count, err)) return false;
  if (node_index >= count) return false;
  const size_t offset = base + save_affix::kNodeSize * node_index;
  save_affix::patch_node(item.payload.data() + offset, node);
  return true;
}

uint32_t UseItem::gem_count(const UseNode& item) {
  if (item.kind != 101 || item.group_counts.empty()) return 0;
  const uint32_t declared = item.group_counts[0];
  const uint32_t available = static_cast<uint32_t>(item.children.size());
  return declared < available ? declared : available;
}

const UseNode* UseItem::gem_at(const UseNode& item, uint32_t index) {
  if (index >= gem_count(item)) return nullptr;
  return &item.children[index];
}

UseNode* UseItem::gem_at(UseNode& item, uint32_t index) {
  if (index >= gem_count(item)) return nullptr;
  return &item.children[index];
}

}  // namespace poq
