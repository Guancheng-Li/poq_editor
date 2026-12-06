#pragma once
// 「存档修改」(.use 存档) tab 专用状态(从 App 拆出)。
// 仅 TabSave / App.cpp 等需要访问处 include 本头;
// App.h 只持 unique_ptr<AppSaveState>, 接入解析实现也不牵连其他 tab 重编。

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "Core/UseFile.h"
#include "Core/UseItem.h"

namespace poq {

struct SaveMemberField {
  int64_t value = 0;
  bool dirty = false;
};

// 道具下拉里的一个格位(快捷栏叠放时 instances 有多条)。
struct SaveItemSlotView {
  uint32_t slot = 0;
  std::string label;
  std::vector<UseItemEntry> instances;
};

// 非固定属性表里的一个来源分组: gem_index=-1 是物品本体, >=0 是第 N 颗镶嵌宝石。
struct SaveAffixGroupView {
  std::string label;
  int gem_index = -1;
  std::vector<UseAffixNode> nodes;
  std::vector<bool> selected;
  std::vector<std::optional<float>> current_values;
};

// Source-file values survive UI reloads; group vectors track surviving source rows.
struct SaveItemSnapshot {
  std::string name;
  std::string alias;
  std::vector<std::optional<int32_t>> fields;
  std::map<int, std::vector<std::optional<float>>> affix_values;
};

struct AppSaveState {
  std::string save_path;                       // 已选择的 .use 文件(空 = 未打开)
  bool loaded = false;                         // 解析成功过; false 时字段禁用, 避免把 0 写回存档
  std::unique_ptr<UseScene> scene;             // 解析结果 + 可写字节缓冲
  std::unique_ptr<const UseScene> read_scene;  // 最近主动读取的文件快照, 编辑和保存不更新
  uint64_t read_generation = 0;
  uint64_t item_edit_revision = 0;
  std::vector<std::string> member_names;       // 下拉文本(如 "扶苏 (player)")
  int member_selected = 0;                     // scene->members 的下标
  std::vector<SaveMemberField> member_fields;  // 与 UseFile::field_defs() 顺序一致
  char member_name_buf[512] = {0};
  char member_alias_buf[512] = {0};
  bool member_identity_loaded = false;
  bool member_identity_dirty = false;
  int64_t money = 0;  // 团队金钱
  bool money_dirty = false;
  std::string note;  // 本页就地提示(不动全局状态栏)
  // 打开时磁盘内容的 FNV-1a 64 哈希; 应用前对比, 检测存档是否被游戏重存。
  uint64_t opened_hash = 0;

  // ---- 道具修改页 ----
  std::vector<SaveItemSlotView> item_slots;
  std::vector<std::string> item_warnings;
  int item_slot_selected = 0;      // item_slots 下标
  int item_instance_selected = 0;  // 当前格位里的第几个对象(叠放)
  int item_member = -1;            // 当前物品所属队员下标
  int item_child = -1;             // 当前物品在队员节点第一组的下标
  bool item_loaded = false;
  std::vector<int64_t> item_fields;  // 与 UseItem::field_defs() 平行
  char item_name_buf[128] = {0};
  char item_alias_buf[128] = {0};
  bool item_name_dirty = false;
  bool item_alias_dirty = false;
  std::vector<SaveAffixGroupView> item_affix_groups;
  std::map<std::vector<int>, SaveItemSnapshot> item_snapshots;
  std::string item_note;  // 道具页就地提示
};

}  // namespace poq
