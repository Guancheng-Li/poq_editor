#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "Core/UseFile.h"
#include "Core/UseItem.h"
#include "UI/ApiSave.h"
#include "UI/App.h"
#include "UI/AppSaveState.h"
#include "UI/TabSaveItemDetail.h"

namespace poq {

namespace save_item {

namespace {

std::string make_slot_label(uint32_t slot, const UseItemEntry& entry) {
  // 30..39 的装备位置(与游戏内角色装备栏一致; 32/33 因角色而异, 以物品名为准)。
  static const char* kEquipNames[10] = {
      "头部", "身躯", "武器", "副手/箭矢", "护腕", "鞋", "戒指", "戒指", "项链", "腰带",
  };
  std::string label;
  if (slot < 24) {
    const int row = static_cast<int>(slot) / 6 + 1;
    const int column = static_cast<int>(slot) % 6 + 1;
    label = "背包 第" + std::to_string(row) + "行第" + std::to_string(column) + "列｜" +
            entry.name + "（" + entry.alias + "）";
  } else if (slot < 30) {
    label = "快捷栏 第" + std::to_string(slot - 23) + "格｜" + entry.name + " ×" +
            std::to_string(entry.stack_count);
  } else {
    const size_t equip_index = static_cast<size_t>(slot - 30);
    const std::string equip_name =
        equip_index < 10 ? kEquipNames[equip_index] : std::string("槽位");
    label = "已装备 " + equip_name + "(槽位" + std::to_string(slot - 29) + ")｜" + entry.name +
            "（" + entry.alias + "）";
  }
  return label;
}

// 当前物品路径 = 队员 path + 第一组子对象下标。
std::vector<int> current_item_path(const AppSaveState& save) {
  std::vector<int> path;
  if (!save.scene || save.item_member < 0 || save.item_child < 0) {
    return path;
  }
  if (static_cast<size_t>(save.item_member) >= save.scene->members.size()) {
    return path;
  }
  path = save.scene->members[static_cast<size_t>(save.item_member)].path;
  path.push_back(save.item_child);
  return path;
}

// 本体分组的下标(gem_index < 0)。添加/清空只作用在它身上, 不动镶嵌宝石。
int body_group_of(const AppSaveState& save) {
  for (size_t i = 0; i < save.item_affix_groups.size(); ++i) {
    if (save.item_affix_groups[i].gem_index < 0) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

void reload_affix_groups(App& app, const UseNode& item) {
  AppSaveState& save = app.save_state();
  ++save.item_edit_revision;
  save.item_affix_groups.clear();
  std::string err;
  SaveAffixGroupView body;
  body.label = "本体";
  body.gem_index = -1;
  if (UseItem::read_affixes(item, &body.nodes, err)) {
    body.selected.assign(body.nodes.size(), false);
    save.item_affix_groups.push_back(std::move(body));
  } else {
    save.item_note = "本体词条链解析失败:" + err;
  }
  const uint32_t gems = UseItem::gem_count(item);
  for (uint32_t i = 0; i < gems; ++i) {
    const UseNode* gem = UseItem::gem_at(item, i);
    if (gem == nullptr) {
      break;
    }
    SaveAffixGroupView group;
    group.label = "镶嵌 " + std::to_string(i + 1) + "：" + gem->name + "（" + gem->alias + "）";
    group.gem_index = static_cast<int>(i);
    if (UseItem::read_affixes(*gem, &group.nodes, err)) {
      group.selected.assign(group.nodes.size(), false);
      save.item_affix_groups.push_back(std::move(group));
    }
  }
  const SaveItemSnapshot* snapshot = current_item_snapshot(save);
  for (SaveAffixGroupView& group : save.item_affix_groups) {
    if (snapshot != nullptr) {
      const auto found = snapshot->affix_values.find(group.gem_index);
      if (found != snapshot->affix_values.end()) {
        group.current_values = found->second;
      }
    }
    group.current_values.resize(group.nodes.size());
  }
}

}  // namespace

const SaveItemSnapshot* current_item_snapshot(const AppSaveState& save) {
  const auto found = save.item_snapshots.find(current_item_path(save));
  return found == save.item_snapshots.end() ? nullptr : &found->second;
}

void remember_affix_provenance(AppSaveState& save, int group_index) {
  auto found = save.item_snapshots.find(current_item_path(save));
  if (found == save.item_snapshots.end()) {
    return;
  }
  const SaveAffixGroupView& group = save.item_affix_groups[static_cast<size_t>(group_index)];
  found->second.affix_values[group.gem_index] = group.current_values;
}

UseNode* current_item_node(App& app) {
  AppSaveState& save = app.save_state();
  if (!save.scene) {
    return nullptr;
  }
  const std::vector<int> path = current_item_path(save);
  if (path.empty()) {
    return nullptr;
  }
  return UseFile::node_at(*save.scene, path);
}

UseNode* affix_owner(UseNode& item, int gem_index) {
  if (gem_index < 0) {
    return &item;
  }
  return UseItem::gem_at(item, static_cast<uint32_t>(gem_index));
}

void load_current_item(App& app) {
  AppSaveState& save = app.save_state();
  save.item_loaded = false;
  save.item_affix_groups.clear();
  if (!save.scene || save.item_slots.empty()) {
    return;
  }
  if (save.item_slot_selected < 0 ||
      static_cast<size_t>(save.item_slot_selected) >= save.item_slots.size()) {
    return;
  }
  const SaveItemSlotView& view = save.item_slots[static_cast<size_t>(save.item_slot_selected)];
  if (view.instances.empty()) {
    return;
  }
  if (save.item_instance_selected < 0 ||
      static_cast<size_t>(save.item_instance_selected) >= view.instances.size()) {
    save.item_instance_selected = 0;
  }
  const UseItemEntry& entry = view.instances[static_cast<size_t>(save.item_instance_selected)];
  save.item_member = entry.member_index;
  save.item_child = entry.child_index;
  UseNode* item = current_item_node(app);
  if (item == nullptr) {
    return;
  }
  const auto& defs = UseItem::field_defs();
  const auto snapshot_entry = save.item_snapshots.try_emplace(current_item_path(save));
  if (snapshot_entry.second) {
    SaveItemSnapshot& snapshot = snapshot_entry.first->second;
    const UseNode* source = save.read_scene != nullptr
                                ? UseFile::node_at(*save.read_scene, current_item_path(save))
                                : nullptr;
    if (source == nullptr) {
      save.item_note = "原始读取快照中没有该物品，请重新读取存档。";
      save.item_snapshots.erase(snapshot_entry.first);
      return;
    }
    snapshot.name = source->name;
    snapshot.alias = source->alias;
    snapshot.fields.resize(defs.size());
    for (size_t field_index = 0; field_index < defs.size(); ++field_index) {
      int32_t value = 0;
      if (defs[field_index].type != "string_ptr" &&
          UseItem::read_field(*source, defs[field_index], &value)) {
        snapshot.fields[field_index] = value;
      }
    }
    const int gem_count = static_cast<int>(UseItem::gem_count(*source));
    for (int gem_index = -1; gem_index < gem_count; ++gem_index) {
      const UseNode* owner =
          gem_index < 0 ? source : UseItem::gem_at(*source, static_cast<uint32_t>(gem_index));
      std::vector<UseAffixNode> nodes;
      std::string error;
      if (owner != nullptr && UseItem::read_affixes(*owner, &nodes, error)) {
        auto& values = snapshot.affix_values[gem_index];
        for (const UseAffixNode& node : nodes) {
          values.push_back(node.value);
        }
      }
    }
  }
  save.item_fields.assign(defs.size(), 0);
  for (size_t i = 0; i < defs.size(); ++i) {
    if (defs[i].type == "string_ptr") {
      continue;
    }
    int32_t value = 0;
    if (UseItem::read_field(*item, defs[i], &value)) {
      save.item_fields[i] = value;
    }
  }
  std::snprintf(save.item_name_buf, sizeof(save.item_name_buf), "%s", item->name.c_str());
  std::snprintf(save.item_alias_buf, sizeof(save.item_alias_buf), "%s", item->alias.c_str());
  save.item_name_dirty = false;
  save.item_alias_dirty = false;
  reload_affix_groups(app, *item);
  save.item_loaded = true;
}

// 重建格位下拉。keep_selection=true 时按"格位号 + 同格序号"恢复选中项。
void rebuild_item_slots(App& app, bool keep_selection) {
  AppSaveState& save = app.save_state();
  uint32_t keep_slot = 0;
  int keep_occurrence = 0;
  if (keep_selection && save.item_slot_selected >= 0 &&
      static_cast<size_t>(save.item_slot_selected) < save.item_slots.size()) {
    const SaveItemSlotView& view = save.item_slots[static_cast<size_t>(save.item_slot_selected)];
    keep_slot = view.slot;
    if (save.item_instance_selected >= 0 &&
        static_cast<size_t>(save.item_instance_selected) < view.instances.size()) {
      keep_occurrence = view.instances[static_cast<size_t>(save.item_instance_selected)].occurrence;
    }
  }
  save.item_slots.clear();
  save.item_warnings.clear();
  save.item_affix_groups.clear();
  save.item_loaded = false;
  save.item_slot_selected = 0;
  save.item_instance_selected = 0;
  save.item_member = -1;
  save.item_child = -1;
  if (!save.scene) {
    return;
  }

  std::vector<UseItemEntry> entries;
  if (!UseItem::list_items(*save.scene, save.member_selected, &entries, &save.item_warnings)) {
    return;
  }
  std::sort(entries.begin(), entries.end(),
            [](const UseItemEntry& left, const UseItemEntry& right) {
              if (left.slot != right.slot) {
                return left.slot < right.slot;
              }
              return left.occurrence < right.occurrence;
            });
  for (const UseItemEntry& entry : entries) {
    if (save.item_slots.empty() || save.item_slots.back().slot != entry.slot) {
      SaveItemSlotView view;
      view.slot = entry.slot;
      view.label = make_slot_label(entry.slot, entry);
      save.item_slots.push_back(std::move(view));
    }
    save.item_slots.back().instances.push_back(entry);
  }
  if (!keep_selection) {
    return;
  }
  for (size_t i = 0; i < save.item_slots.size(); ++i) {
    if (save.item_slots[i].slot != keep_slot) {
      continue;
    }
    save.item_slot_selected = static_cast<int>(i);
    for (size_t k = 0; k < save.item_slots[i].instances.size(); ++k) {
      if (save.item_slots[i].instances[k].occurrence == keep_occurrence) {
        save.item_instance_selected = static_cast<int>(k);
        break;
      }
    }
    break;
  }
}

void prepare_item_selection(App& app) {
  AppSaveState& save = app.save_state();
  if (save.item_slots.empty()) {
    rebuild_item_slots(app, false);
  }
  if (save.item_slot_selected < 0 ||
      static_cast<size_t>(save.item_slot_selected) >= save.item_slots.size()) {
    save.item_slot_selected = 0;
  }
  if (!save.item_slots.empty()) {
    const size_t instance_count =
        save.item_slots[static_cast<size_t>(save.item_slot_selected)].instances.size();
    if (save.item_instance_selected < 0 ||
        static_cast<size_t>(save.item_instance_selected) >= instance_count) {
      save.item_instance_selected = 0;
    }
  }
}

void select_item_slot(App& app, int slot_index) {
  AppSaveState& save = app.save_state();
  if (slot_index != save.item_slot_selected) {
    const std::string error = flush_item_identity(app);
    if (!error.empty()) {
      save.item_note = error;
      return;
    }
    save.item_slot_selected = slot_index;
    save.item_instance_selected = 0;
  }
}

void select_item_instance(App& app, int instance_index) {
  const std::string error = flush_item_identity(app);
  if (!error.empty()) {
    app.save_state().item_note = error;
    return;
  }
  app.save_state().item_instance_selected = instance_index;
}

bool refresh_selected_item(App& app) {
  AppSaveState& save = app.save_state();
  const SaveItemSlotView* selected_view =
      save.item_slots.empty() ? nullptr
                              : &save.item_slots[static_cast<size_t>(save.item_slot_selected)];
  const UseItemEntry* selected_entry =
      (selected_view != nullptr) && save.item_instance_selected >= 0 &&
              static_cast<size_t>(save.item_instance_selected) < selected_view->instances.size()
          ? &selected_view->instances[static_cast<size_t>(save.item_instance_selected)]
          : nullptr;
  if (selected_entry == nullptr) {
    return false;
  }
  if (!save.item_loaded || save.item_member != selected_entry->member_index ||
      save.item_child != selected_entry->child_index) {
    load_current_item(app);
  }
  return true;
}

std::string flush_item_identity(App& app) {
  AppSaveState& save = app.save_state();
  if (!save.item_loaded || (!save.item_name_dirty && !save.item_alias_dirty)) {
    return "";
  }
  UseNode* item = current_item_node(app);
  if (item == nullptr) {
    return "当前道具已变化，未保存名字或别名。";
  }
  UseNode edited;
  edited.kind = item->kind;
  edited.payload = item->payload;
  if (!UseFile::refresh_header(edited) ||
      (save.item_name_dirty && !UseItem::set_name(edited, save.item_name_buf)) ||
      (save.item_alias_dirty && !UseItem::set_alias(edited, save.item_alias_buf))) {
    return "道具名字、别名不能为空，且必须是游戏能够完整表示的 GBK 文本。";
  }
  item->payload = std::move(edited.payload);
  item->name = std::move(edited.name);
  item->alias = std::move(edited.alias);
  item->name_off = edited.name_off;
  item->alias_off = edited.alias_off;
  item->a = edited.a;
  save.item_name_dirty = false;
  save.item_alias_dirty = false;
  return "";
}

void commit_item_name(App& app, UseNode& item) {
  AppSaveState& save = app.save_state();
  if (!UseItem::set_name(item, save.item_name_buf)) {
    save.item_note = "道具名字写入失败(不能为空, 且必须是有效 GBK 文本)。";
    std::snprintf(save.item_name_buf, sizeof(save.item_name_buf), "%s", item.name.c_str());
  } else {
    save.item_note = "名字已写入内存缓冲(未落盘)。";
    rebuild_item_slots(app, true);
    load_current_item(app);
  }
}

void commit_item_alias(App& app, UseNode& item) {
  AppSaveState& save = app.save_state();
  if (!UseItem::set_alias(item, save.item_alias_buf)) {
    save.item_note = "道具别名写入失败(不能为空)。";
    std::snprintf(save.item_alias_buf, sizeof(save.item_alias_buf), "%s", item.alias.c_str());
  } else {
    save.item_note = "别名已写入内存缓冲(未落盘)。";
    rebuild_item_slots(app, true);
    load_current_item(app);
  }
}

void commit_item_field(AppSaveState& save, UseNode& item, std::size_t field_index,
                       const BasicFieldCfg& def, int value) {
  save.item_fields[field_index] = value;
  UseItem::write_field(item, def, value);
  save.item_note = "字段已写入内存缓冲(未落盘)。";
}

bool write_affix_group(App& app, int group_index, std::string* error) {
  AppSaveState& save = app.save_state();
  UseNode* item = current_item_node(app);
  if (item == nullptr) {
    return false;
  }
  if (group_index < 0 || static_cast<size_t>(group_index) >= save.item_affix_groups.size()) {
    return false;
  }
  SaveAffixGroupView& group = save.item_affix_groups[static_cast<size_t>(group_index)];
  UseNode* owner = affix_owner(*item, group.gem_index);
  if (owner == nullptr) {
    return false;
  }
  return UseItem::write_affixes(*owner, group.nodes, *error);
}

void add_body_affix(App& app, UseNode& item) {
  AppSaveState& save = app.save_state();
  const int body_index = body_group_of(save);
  if (body_index >= 0) {
    SaveAffixGroupView& group = save.item_affix_groups[static_cast<size_t>(body_index)];
    UseAffixNode node;
    node.active = 1;
    group.nodes.push_back(node);
    group.selected.push_back(false);
    group.current_values.push_back(std::nullopt);
    std::string error;
    if (write_affix_group(app, body_index, &error)) {
      remember_affix_provenance(save, body_index);
      save.item_note = "已在本体添加一条词条(未落盘)。";
    } else {
      save.item_note = "添加失败:" + error;
    }
    reload_affix_groups(app, item);  // 失败时也会丢掉这条没落地的行
  }
}

void delete_selected_affixes(App& app, UseNode& item) {
  AppSaveState& save = app.save_state();
  // 勾选在哪个分组就删哪个分组: 本体与每颗宝石各自独立改写。
  std::string error;
  bool removed = false;
  bool failed = false;
  for (size_t group_index = 0; group_index < save.item_affix_groups.size(); ++group_index) {
    SaveAffixGroupView& group = save.item_affix_groups[group_index];
    const size_t before = group.nodes.size();
    for (int row = static_cast<int>(group.nodes.size()) - 1; row >= 0; --row) {
      if (row < static_cast<int>(group.selected.size()) &&
          group.selected[static_cast<size_t>(row)]) {
        group.nodes.erase(group.nodes.begin() + row);
        group.selected.erase(group.selected.begin() + row);
        group.current_values.erase(group.current_values.begin() + row);
      }
    }
    if (group.nodes.size() == before) {
      continue;
    }
    if (!write_affix_group(app, static_cast<int>(group_index), &error)) {
      failed = true;
      break;
    }
    remember_affix_provenance(save, static_cast<int>(group_index));
    removed = true;
  }
  if (failed) {
    save.item_note = "删除失败:" + error;
    reload_affix_groups(app, item);
  } else if (removed) {
    save.item_note = "已删除选中词条(未落盘)。";
    reload_affix_groups(app, item);
  }
}

void clear_body_affixes(App& app, UseNode& item) {
  AppSaveState& save = app.save_state();
  const int body_index = body_group_of(save);
  if (body_index >= 0) {
    SaveAffixGroupView& group = save.item_affix_groups[static_cast<size_t>(body_index)];
    group.nodes.clear();
    group.selected.clear();
    group.current_values.clear();
    std::string error;
    if (write_affix_group(app, body_index, &error)) {
      remember_affix_provenance(save, body_index);
      save.item_note = "已清空本体词条(未落盘)。";
    } else {
      save.item_note = "清空失败:" + error;
    }
    reload_affix_groups(app, item);
  }
}

void patch_item_affix(AppSaveState& save, UseNode& owner, std::size_t row,
                      const UseAffixNode& node) {
  UseItem::patch_affix(owner, row, node);
  save.item_note = "词条已写入内存缓冲(未落盘)。";
}

}  // namespace save_item

void save_rebuild_item_lists(App& app) {
  save_item::rebuild_item_slots(app, false);
}

}  // namespace poq
