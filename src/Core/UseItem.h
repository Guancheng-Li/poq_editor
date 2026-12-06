#pragma once

// `.use` 存档道具编辑: 固定字段、尾部数值词条、镶嵌宝石子对象。
// 依据 docs/20261130_use_item_editor_design.md:
//   - 物品是队员节点第一组的 101 号子对象, 格位字段在 A+0x120/A+0x124;
//   - 只列出格位 0..39(24 背包 + 6 快捷 + 10 装备), 200~239 等其他位置不进入列表;
//   - 词条区 = payload 尾部 [节点数][N×44 字节][payload 长度], 每个节点独立编辑;
//   - 宝石是物品节点第一组的 101 号子对象, 自身带独立词条链。

#include <cstdint>
#include <string>
#include <vector>

#include "Core/OffsetsConfig.h"
#include "Core/SaveAffixNode.h"
#include "Core/UseFile.h"

namespace poq {

using UseAffixNode = SaveAffixNode;

// 道具下拉中的一条物品记录。
struct UseItemEntry {
  int member_index = 0;
  int child_index = -1;  // 队员节点第一组子对象下标
  uint32_t slot = 0;     // 0..23 背包 / 24..29 快捷栏 / 30..39 已装备
  int occurrence = 0;    // 同一格位中的第几个对象(叠放时区分)
  int stack_count = 1;   // 该格位对象总数
  std::string name;
  std::string alias;
  int32_t type = 0;
};

class UseItem {
public:
  // .use 固定字段控件规则(沿用内存道具页的枚举/范围/联动, 偏移换成文件语义)。
  static const std::vector<BasicFieldCfg>& field_defs();

  // 列出某队员第一组里格位 0..39 的直接物品。异常格位跳过并写 warning。
  static bool list_items(const UseScene& scene, int member_index, std::vector<UseItemEntry>* out,
                         std::vector<std::string>* warnings);

  // 固定字段读写(相对物品自己的 A)。
  static bool read_field(const UseNode& item, const BasicFieldCfg& def, int32_t* out);
  static bool write_field(UseNode& item, const BasicFieldCfg& def, int32_t value);

  // 名字/别名(允许变长, 调用后 payload 首尾长度已同步)。
  static bool set_name(UseNode& item, const std::string& utf8_name);
  static bool set_alias(UseNode& item, const std::string& alias);

  // 解析/改写尾部词条链。
  static bool read_affixes(const UseNode& item, std::vector<UseAffixNode>* out, std::string& err);
  static bool write_affixes(UseNode& item, const std::vector<UseAffixNode>& nodes,
                            std::string& err);
  // 原位改写指定节点的负载, 保留标记及其他节点的字节。
  static bool patch_affix(UseNode& item, size_t node_index, const UseAffixNode& node);

  // 镶嵌宝石子对象(物品第一组子对象, 均为 101 号)。
  static uint32_t gem_count(const UseNode& item);
  static const UseNode* gem_at(const UseNode& item, uint32_t index);
  static UseNode* gem_at(UseNode& item, uint32_t index);
};

}  // namespace poq
