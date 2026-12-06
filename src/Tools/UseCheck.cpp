#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "Core/UseFile.h"
#include "Core/UseFileInternal.h"
#include "Core/UseItem.h"

namespace {

// 备份名必须是 <源路径(含扩展名)>.YYYYMMDDHHMMSS.bak —— 14 位时间戳, 与
// Core/FileBackup.h 的统一定义一致(use / gam / H2 三处都用它)。
bool looks_like_timestamped_backup(const std::wstring& source, const std::wstring& backup) {
  const size_t expected_size = source.size() + 1 + 14 + 4;
  if (backup.size() != expected_size) return false;
  if (backup.compare(0, source.size(), source) != 0) return false;
  if (backup[source.size()] != L'.') return false;
  for (size_t i = 0; i < 14; ++i) {
    const wchar_t digit = backup[source.size() + 1 + i];
    if (digit < L'0' || digit > L'9') return false;
  }
  return backup.compare(backup.size() - 4, 4, L".bak") == 0;
}

std::string wide_path_to_narrow(const std::wstring& path) {
  std::string out(path.size(), '\0');
  const int written =
      ::WideCharToMultiByte(CP_ACP, 0, path.c_str(), static_cast<int>(path.size()), &out[0],
                            static_cast<int>(out.size()), nullptr, nullptr);
  if (written <= 0) return std::string();
  out.resize(static_cast<size_t>(written));
  return out;
}

// 打开备份自检: 时间戳命名 + 副本能被重新解析。
int run_backup_test(const char* source_path) {
  wchar_t temp_dir[MAX_PATH] = {0};
  if (::GetTempPathW(MAX_PATH, temp_dir) == 0) {
    std::printf("FAIL: GetTempPathW\n");
    return 1;
  }
  wchar_t wide_arg[MAX_PATH] = {0};
  if (::MultiByteToWideChar(CP_ACP, 0, source_path, -1, wide_arg, MAX_PATH) == 0) {
    std::printf("FAIL: MultiByteToWideChar\n");
    return 1;
  }
  const std::wstring source = std::wstring(temp_dir) + L"poq_use_backup_test.use";
  ::DeleteFileW(source.c_str());
  if (!::CopyFileW(wide_arg, source.c_str(), FALSE)) {
    std::printf("FAIL: CopyFileW(源文件 -> 临时源)\n");
    return 1;
  }

  std::wstring backup;
  if (!poq::UseFile::backup_with_timestamp(source, &backup)) {
    std::printf("FAIL: backup_with_timestamp\n");
    ::DeleteFileW(source.c_str());
    return 1;
  }
  const std::string backup_narrow = wide_path_to_narrow(backup);
  poq::UseScene backup_scene;
  std::string err;
  const bool parsed =
      !backup_narrow.empty() && poq::UseFile::load(backup_narrow, backup_scene, err);
  const bool name_ok = looks_like_timestamped_backup(source, backup);
  std::printf("backup-test: name=%s parsed=%d members=%zu\n", name_ok ? "OK" : "BAD",
              parsed ? 1 : 0, backup_scene.members.size());
  if (!name_ok) std::printf("  实际备份名: %s\n", wide_path_to_narrow(backup).c_str());
  ::DeleteFileW(backup.c_str());
  ::DeleteFileW(source.c_str());
  if (!name_ok || !parsed || backup_scene.members.empty()) {
    std::printf("FAIL: backup path\n");
    return 1;
  }
  std::printf("PASS: backup path\n");
  return 0;
}

poq::UseNode* item_node(poq::UseScene& scene, const poq::UseItemEntry& entry) {
  if (entry.member_index < 0 || static_cast<size_t>(entry.member_index) >= scene.members.size())
    return nullptr;
  std::vector<int> path = scene.members[static_cast<size_t>(entry.member_index)].path;
  path.push_back(entry.child_index);
  return poq::UseFile::node_at(scene, path);
}

const poq::BasicFieldCfg* find_item_field(const char* label) {
  for (const poq::BasicFieldCfg& field : poq::UseItem::field_defs())
    if (field.label == label) return &field;
  return nullptr;
}

// 物品 payload 里最长的一段带换行的文本(G_Info 展示文本), 用于验证内容未变。
std::string longest_multiline_text(const poq::UseNode& node) {
  std::string best;
  for (size_t offset = 4; offset + 4 < node.payload.size(); ++offset) {
    std::string text;
    size_t next = 0;
    if (!poq::UseFile::read_inner_string(node, offset, &text, &next)) continue;
    if (text.find('\n') == std::string::npos) continue;
    if (text.size() > best.size()) best = text;
  }
  return best;
}

int run_item_test(const char* source_path) {
  char temp_dir[MAX_PATH] = {0};
  if (::GetTempPathA(MAX_PATH, temp_dir) == 0) {
    std::printf("FAIL: GetTempPath\n");
    return 1;
  }
  const std::string copy_path = std::string(temp_dir) + "poq_use_itemtest.use";
  ::DeleteFileA(copy_path.c_str());
  if (!::CopyFileA(source_path, copy_path.c_str(), FALSE)) {
    std::printf("FAIL: CopyFile\n");
    return 1;
  }

  poq::UseScene scene;
  std::string err;
  if (!poq::UseFile::load(copy_path, scene, err)) {
    std::printf("FAIL load: %s\n", err.c_str());
    return 1;
  }
  std::vector<poq::UseItemEntry> items;
  std::vector<std::string> warnings;
  if (!poq::UseItem::list_items(scene, 0, &items, &warnings) || items.empty()) {
    std::printf("FAIL: list_items (%zu items, %zu warnings)\n", items.size(), warnings.size());
    return 1;
  }
  std::printf("items=%zu warnings=%zu\n", items.size(), warnings.size());
  size_t node_total = 0;
  size_t gem_total = 0;
  for (const poq::UseItemEntry& entry : items) {
    const poq::UseNode* node = item_node(scene, entry);
    if (!node) continue;
    std::vector<poq::UseAffixNode> nodes;
    std::string affix_err;
    if (poq::UseItem::read_affixes(*node, &nodes, affix_err)) node_total += nodes.size();
    gem_total += poq::UseItem::gem_count(*node);
  }
  std::printf("affix nodes=%zu gems=%zu\n", node_total, gem_total);

  // 选一件带词条的物品做变长名字 + 固定字段 + 单节点/整链写回测试。
  poq::UseItemEntry* target = nullptr;
  poq::UseNode* target_node = nullptr;
  std::vector<poq::UseAffixNode> nodes;
  for (poq::UseItemEntry& entry : items) {
    poq::UseNode* node = item_node(scene, entry);
    if (!node) continue;
    std::vector<poq::UseAffixNode> candidate;
    std::string affix_err;
    if (!poq::UseItem::read_affixes(*node, &candidate, affix_err) || candidate.empty()) continue;
    target = &entry;
    target_node = node;
    nodes = candidate;
    break;
  }
  if (!target || !target_node) {
    std::printf("FAIL: no item with affixes\n");
    return 1;
  }
  const std::string old_name = target_node->name;
  const std::string old_alias = target_node->alias;
  const std::string old_ginfo = longest_multiline_text(*target_node);
  const char* price_label = "基准价格";
  const poq::BasicFieldCfg* price_field = find_item_field(price_label);
  int32_t price_before = 0;
  if (!price_field || !poq::UseItem::read_field(*target_node, *price_field, &price_before)) {
    std::printf("FAIL: read price\n");
    return 1;
  }
  const uint32_t target_slot = target->slot;
  const int target_occurrence = target->occurrence;
  const size_t target_gems = poq::UseItem::gem_count(*target_node);
  const float value_before = nodes[0].value;
  const int32_t node_id = nodes[0].id;

  if (!poq::UseItem::set_name(*target_node, old_name + "A") ||
      !poq::UseItem::set_alias(*target_node, old_alias + "b") ||
      !poq::UseItem::write_field(*target_node, *price_field, price_before + 100)) {
    std::printf("FAIL: item edit\n");
    return 1;
  }
  nodes[0].value = value_before + 7.0f;
  const auto before_patch = target_node->payload;
  const size_t value_offset =
      before_patch.size() - 4 - poq::save_affix::kNodeSize * nodes.size() + 0x1c;
  if (!poq::UseItem::patch_affix(*target_node, 0, nodes[0])) {
    std::printf("FAIL: patch affix\n");
    return 1;
  }
  auto normalized_patch = target_node->payload;
  const bool patch_changed =
      normalized_patch.size() == before_patch.size() && normalized_patch != before_patch;
  if (patch_changed) {
    std::memcpy(normalized_patch.data() + value_offset, before_patch.data() + value_offset, 4);
  }
  if (!patch_changed || normalized_patch != before_patch) {
    std::printf("FAIL: patch changed bytes outside one affix value\n");
    return 1;
  }
  // 整链写回(节点数不变)也要保持每个节点内容。
  if (!poq::UseItem::write_affixes(*target_node, nodes, err)) {
    std::printf("FAIL: write affixes: %s\n", err.c_str());
    return 1;
  }
  if (!poq::UseFile::save(copy_path, scene, err)) {
    std::printf("FAIL save: %s\n", err.c_str());
    return 1;
  }

  poq::UseScene reloaded;
  if (!poq::UseFile::load(copy_path, reloaded, err)) {
    std::printf("FAIL reload: %s\n", err.c_str());
    return 1;
  }
  std::vector<poq::UseItemEntry> reloaded_items;
  if (!poq::UseItem::list_items(reloaded, 0, &reloaded_items, nullptr)) {
    std::printf("FAIL reload list\n");
    return 1;
  }
  const poq::UseItemEntry* found = nullptr;
  for (const poq::UseItemEntry& entry : reloaded_items) {
    if (entry.slot == target_slot && entry.occurrence == target_occurrence) {
      found = &entry;
      break;
    }
  }
  if (!found) {
    std::printf("FAIL: item not found after save\n");
    return 1;
  }
  poq::UseNode* found_node = item_node(reloaded, *found);
  std::vector<poq::UseAffixNode> reloaded_nodes;
  if (!found_node || !poq::UseItem::read_affixes(*found_node, &reloaded_nodes, err)) {
    std::printf("FAIL: reloaded affixes: %s\n", err.c_str());
    return 1;
  }
  int32_t price_after = 0;
  poq::UseItem::read_field(*found_node, *price_field, &price_after);
  const bool ok = found_node->name == old_name + "A" && found_node->alias == old_alias + "b" &&
                  price_after == price_before + 100 && reloaded_nodes == nodes &&
                  reloaded_nodes.front().id == node_id &&
                  longest_multiline_text(*found_node) == old_ginfo &&
                  poq::UseItem::gem_count(*found_node) == target_gems;
  std::printf(
      "item-test: slot=%u name=%s alias=%s price=%d->%d nodes=%zu->%zu ginfo_same=%d "
      "gems=%zu->%zu\n",
      static_cast<unsigned>(target_slot), found_node->name.c_str(), found_node->alias.c_str(),
      static_cast<int>(price_before), static_cast<int>(price_after), nodes.size(),
      reloaded_nodes.size(), longest_multiline_text(*found_node) == old_ginfo ? 1 : 0, target_gems,
      static_cast<size_t>(poq::UseItem::gem_count(*found_node)));
  if (!ok) {
    std::printf("FAIL: item write path\n");
    return 1;
  }
  std::printf("PASS: item write path\n");

  // ---- 结构编辑: 添加一条词条 -> 存盘重开 -> 删除 -> 存盘重开 ----
  std::vector<poq::UseAffixNode> added = nodes;
  poq::UseAffixNode extra;
  extra.id = node_id;
  extra.active = 0;
  extra.color = 2;
  extra.value = 3.0f;
  extra.a = 1.25f;
  extra.c = -2.5f;
  extra.reserved14 = 0x12345678u;
  extra.reserved20 = 0x71f0203au;
  extra.reserved28 = 0xface0123u;
  added.push_back(extra);
  if (!poq::UseItem::write_affixes(*found_node, added, err) ||
      !poq::UseFile::save(copy_path, reloaded, err)) {
    std::printf("FAIL: add affix node: %s\n", err.c_str());
    return 1;
  }
  poq::UseScene added_scene;
  if (!poq::UseFile::load(copy_path, added_scene, err)) {
    std::printf("FAIL: reload after add: %s\n", err.c_str());
    return 1;
  }
  std::vector<poq::UseItemEntry> added_items;
  poq::UseItem::list_items(added_scene, 0, &added_items, nullptr);
  const poq::UseItemEntry* added_entry = nullptr;
  for (const poq::UseItemEntry& entry : added_items)
    if (entry.slot == target_slot && entry.occurrence == target_occurrence) added_entry = &entry;
  poq::UseNode* added_node = added_entry ? item_node(added_scene, *added_entry) : nullptr;
  std::vector<poq::UseAffixNode> added_nodes;
  if (!added_node || !poq::UseItem::read_affixes(*added_node, &added_nodes, err) ||
      added_nodes != added) {
    std::printf("FAIL: duplicate ID, coefficient, reserved word or node order after reload\n");
    return 1;
  }
  added_nodes.pop_back();
  if (!poq::UseItem::write_affixes(*added_node, added_nodes, err) ||
      !poq::UseFile::save(copy_path, added_scene, err)) {
    std::printf("FAIL: remove affix node: %s\n", err.c_str());
    return 1;
  }
  poq::UseScene removed_scene;
  if (!poq::UseFile::load(copy_path, removed_scene, err)) {
    std::printf("FAIL: reload after remove: %s\n", err.c_str());
    return 1;
  }
  std::vector<poq::UseItemEntry> removed_items;
  poq::UseItem::list_items(removed_scene, 0, &removed_items, nullptr);
  const poq::UseItemEntry* removed_entry = nullptr;
  for (const poq::UseItemEntry& entry : removed_items)
    if (entry.slot == target_slot && entry.occurrence == target_occurrence) removed_entry = &entry;
  poq::UseNode* removed_node = removed_entry ? item_node(removed_scene, *removed_entry) : nullptr;
  std::vector<poq::UseAffixNode> removed_nodes;
  if (!removed_node || !poq::UseItem::read_affixes(*removed_node, &removed_nodes, err) ||
      removed_nodes != nodes) {
    std::printf("FAIL: original affix list not restored\n");
    return 1;
  }
  std::printf("PASS: affix add/remove (%zu nodes)\n", nodes.size());

  // ---- 宝石: 只改子对象词条, 父物品同位置节点保持不变 ----
  const uint32_t gem_count = poq::UseItem::gem_count(*removed_node);
  if (gem_count > 0) {
    poq::UseNode* gem = poq::UseItem::gem_at(*removed_node, 0);
    std::vector<poq::UseAffixNode> gem_nodes;
    std::vector<poq::UseAffixNode> body_nodes;
    if (gem && poq::UseItem::read_affixes(*gem, &gem_nodes, err) && !gem_nodes.empty() &&
        poq::UseItem::read_affixes(*removed_node, &body_nodes, err) && !body_nodes.empty()) {
      const float gem_before = gem_nodes[0].value;
      const float body_before = body_nodes[0].value;
      const auto body_payload = removed_node->payload;
      gem_nodes[0].value = gem_before + 5.0f;
      if (!poq::UseItem::patch_affix(*gem, 0, gem_nodes[0]) ||
          !poq::UseFile::save(copy_path, removed_scene, err)) {
        std::printf("FAIL: gem edit save: %s\n", err.c_str());
        return 1;
      }
      poq::UseScene gem_scene;
      if (!poq::UseFile::load(copy_path, gem_scene, err)) {
        std::printf("FAIL: gem reload: %s\n", err.c_str());
        return 1;
      }
      std::vector<poq::UseItemEntry> gem_items;
      poq::UseItem::list_items(gem_scene, 0, &gem_items, nullptr);
      const poq::UseItemEntry* gem_entry = nullptr;
      for (const poq::UseItemEntry& entry : gem_items)
        if (entry.slot == target_slot && entry.occurrence == target_occurrence) gem_entry = &entry;
      poq::UseNode* gem_item = gem_entry ? item_node(gem_scene, *gem_entry) : nullptr;
      poq::UseNode* gem_child = gem_item ? poq::UseItem::gem_at(*gem_item, 0) : nullptr;
      std::vector<poq::UseAffixNode> gem_after;
      std::vector<poq::UseAffixNode> body_after;
      const bool other_gems_preserved =
          (gem_item != nullptr) && gem_item->children.size() == removed_node->children.size() &&
          std::equal(gem_item->children.begin() + 1, gem_item->children.end(),
                     removed_node->children.begin() + 1,
                     [](const auto& actual, const auto& original) {
                       return actual.payload == original.payload;
                     });
      const bool gem_ok =
          (gem_child != nullptr) && poq::UseItem::read_affixes(*gem_child, &gem_after, err) &&
          poq::UseItem::read_affixes(*gem_item, &body_after, err) && gem_after == gem_nodes &&
          body_after == body_nodes && gem_item->payload == body_payload && other_gems_preserved;
      std::printf("gem-test: value %.3f->%.3f body %.3f->%.3f\n", gem_before,
                  gem_after.empty() ? 0.0f : gem_after[0].value, body_before,
                  body_after.empty() ? 0.0f : body_after[0].value);
      if (!gem_ok) {
        std::printf("FAIL: gem write path\n");
        return 1;
      }
      std::printf("PASS: gem write path\n");
    }
  }

  // ---- 零节点物品: 添加第一条词条 -> 存盘重开 -> 清空 ----
  poq::UseNode* zero_node = nullptr;
  uint32_t zero_slot = 0;
  int zero_occurrence = 0;
  for (const poq::UseItemEntry& entry : removed_items) {
    poq::UseNode* node = item_node(removed_scene, entry);
    if (!node) continue;
    std::vector<poq::UseAffixNode> list;
    std::string affix_err;
    if (!poq::UseItem::read_affixes(*node, &list, affix_err) || !list.empty()) continue;
    zero_node = node;
    zero_slot = entry.slot;
    zero_occurrence = entry.occurrence;
    break;
  }
  if (zero_node) {
    std::vector<poq::UseAffixNode> one;
    poq::UseAffixNode first;
    first.id = 0x04;
    first.active = 1;
    first.value = 1.0f;
    one.push_back(first);
    if (!poq::UseItem::write_affixes(*zero_node, one, err) ||
        !poq::UseFile::save(copy_path, removed_scene, err)) {
      std::printf("FAIL: zero-node add: %s\n", err.c_str());
      return 1;
    }
    poq::UseScene zero_scene;
    if (!poq::UseFile::load(copy_path, zero_scene, err)) {
      std::printf("FAIL: zero-node reload: %s\n", err.c_str());
      return 1;
    }
    std::vector<poq::UseItemEntry> zero_items;
    poq::UseItem::list_items(zero_scene, 0, &zero_items, nullptr);
    const poq::UseItemEntry* zero_entry = nullptr;
    for (const poq::UseItemEntry& entry : zero_items)
      if (entry.slot == zero_slot && entry.occurrence == zero_occurrence) zero_entry = &entry;
    poq::UseNode* zero_after = zero_entry ? item_node(zero_scene, *zero_entry) : nullptr;
    std::vector<poq::UseAffixNode> zero_list;
    if (!zero_after || !poq::UseItem::read_affixes(*zero_after, &zero_list, err) ||
        zero_list.size() != 1 || zero_list[0].id != first.id) {
      std::printf("FAIL: zero-node item did not get first affix\n");
      return 1;
    }
    zero_list.clear();
    if (!poq::UseItem::write_affixes(*zero_after, zero_list, err) ||
        !poq::UseFile::save(copy_path, zero_scene, err)) {
      std::printf("FAIL: zero-node clear: %s\n", err.c_str());
      return 1;
    }
    poq::UseScene cleared_scene;
    if (!poq::UseFile::load(copy_path, cleared_scene, err)) {
      std::printf("FAIL: zero-node clear reload: %s\n", err.c_str());
      return 1;
    }
    std::printf("PASS: zero-node add/clear (slot=%u)\n", static_cast<unsigned>(zero_slot));
  }

  // ---- 强制走一遍零节点布局: 清空 -> 加回第一条 -> 恢复原链 ----
  {
    std::vector<poq::UseAffixNode> empty_list;
    if (!poq::UseItem::write_affixes(*removed_node, empty_list, err) ||
        !poq::UseFile::save(copy_path, removed_scene, err)) {
      std::printf("FAIL: clear all affixes: %s\n", err.c_str());
      return 1;
    }
    poq::UseScene cleared;
    if (!poq::UseFile::load(copy_path, cleared, err)) {
      std::printf("FAIL: cleared reload: %s\n", err.c_str());
      return 1;
    }
    std::vector<poq::UseItemEntry> cleared_items;
    poq::UseItem::list_items(cleared, 0, &cleared_items, nullptr);
    const poq::UseItemEntry* cleared_entry = nullptr;
    for (const poq::UseItemEntry& entry : cleared_items)
      if (entry.slot == target_slot && entry.occurrence == target_occurrence)
        cleared_entry = &entry;
    poq::UseNode* cleared_node = cleared_entry ? item_node(cleared, *cleared_entry) : nullptr;
    std::vector<poq::UseAffixNode> cleared_list;
    if (!cleared_node || !poq::UseItem::read_affixes(*cleared_node, &cleared_list, err) ||
        !cleared_list.empty()) {
      std::printf("FAIL: clear did not produce zero nodes\n");
      return 1;
    }
    std::vector<poq::UseAffixNode> first_list;
    poq::UseAffixNode first;
    first.id = 0x04;
    first.active = 1;
    first.value = 2.0f;
    first_list.push_back(first);
    if (!poq::UseItem::write_affixes(*cleared_node, first_list, err) ||
        !poq::UseFile::save(copy_path, cleared, err)) {
      std::printf("FAIL: first affix on zero node: %s\n", err.c_str());
      return 1;
    }
    poq::UseScene first_scene;
    if (!poq::UseFile::load(copy_path, first_scene, err)) {
      std::printf("FAIL: first affix reload: %s\n", err.c_str());
      return 1;
    }
    std::vector<poq::UseItemEntry> first_items;
    poq::UseItem::list_items(first_scene, 0, &first_items, nullptr);
    const poq::UseItemEntry* first_entry = nullptr;
    for (const poq::UseItemEntry& entry : first_items)
      if (entry.slot == target_slot && entry.occurrence == target_occurrence) first_entry = &entry;
    poq::UseNode* first_node = first_entry ? item_node(first_scene, *first_entry) : nullptr;
    std::vector<poq::UseAffixNode> first_after;
    if (!first_node || !poq::UseItem::read_affixes(*first_node, &first_after, err) ||
        first_after.size() != 1 || first_after[0].id != first.id) {
      std::printf("FAIL: first affix not written\n");
      return 1;
    }
    // 恢复原链, 保证后续宝石测试看到的是原始内容。
    if (!poq::UseItem::write_affixes(*first_node, nodes, err) ||
        !poq::UseFile::save(copy_path, first_scene, err)) {
      std::printf("FAIL: restore affixes: %s\n", err.c_str());
      return 1;
    }
    poq::UseScene restored;
    if (!poq::UseFile::load(copy_path, restored, err)) {
      std::printf("FAIL: restore reload: %s\n", err.c_str());
      return 1;
    }
    std::printf("PASS: zero-node clear/add layout\n");
  }

  // ---- 其他队员各自独立列出物品 ----
  for (size_t member_index = 1; member_index < scene.members.size(); ++member_index) {
    std::vector<poq::UseItemEntry> member_items;
    if (!poq::UseItem::list_items(scene, static_cast<int>(member_index), &member_items, nullptr)) {
      std::printf("FAIL: member %zu list\n", member_index);
      return 1;
    }
    std::printf("member %zu items=%zu\n", member_index, member_items.size());
  }
  return 0;
}

// 在临时副本上做一轮"读 -> 改 -> 存 -> 重新解析"自检, 不接触原始存档。
int run_write_test(const char* source_path) {
  char temp_dir[MAX_PATH] = {0};
  if (::GetTempPathA(MAX_PATH, temp_dir) == 0) {
    std::printf("FAIL: GetTempPath\n");
    return 1;
  }
  const std::string copy_path = std::string(temp_dir) + "poq_use_writetest.use";
  ::DeleteFileA(copy_path.c_str());
  if (!::CopyFileA(source_path, copy_path.c_str(), FALSE)) {
    std::printf("FAIL: CopyFile\n");
    return 1;
  }

  poq::UseScene scene;
  std::string err;
  if (!poq::UseFile::load(copy_path, scene, err)) {
    std::printf("FAIL load: %s\n", err.c_str());
    ::DeleteFileA(copy_path.c_str());
    return 1;
  }
  if (scene.members.empty()) {
    std::printf("FAIL: no member\n");
    ::DeleteFileA(copy_path.c_str());
    return 1;
  }
  const std::vector<uint8_t> before = scene.buf;
  const poq::UseMember& member = scene.members[0];

  const auto& definitions = poq::UseFile::field_defs();
  const auto find_field_index = [&definitions](const char* key) {
    for (size_t field_index = 0; field_index < definitions.size(); ++field_index) {
      if (std::strcmp(definitions[field_index].key, key) == 0) {
        return field_index;
      }
    }
    return definitions.size();
  };
  const size_t level_index = find_field_index("level");
  const size_t strength_index = find_field_index("str");
  const size_t skill_points_index = find_field_index("skill_points");

  constexpr size_t kStrengthMirrorOffset = 0x2a4;
  int64_t level_before = 0;
  int64_t strength_before = 0;
  uint32_t strength_mirror_before = 0;
  int64_t skill_points_before = 0;
  if (!poq::UseFile::read_field(scene, member, level_index, &level_before) ||
      !poq::UseFile::read_field(scene, member, strength_index, &strength_before) ||
      !poq::UseFile::read_inner_dword(scene.root, scene.root.a + kStrengthMirrorOffset,
                                      &strength_mirror_before) ||
      !poq::UseFile::read_field(scene, member, skill_points_index, &skill_points_before)) {
    std::printf("FAIL: read_field\n");
    ::DeleteFileA(copy_path.c_str());
    return 1;
  }
  const int64_t level_to_write = level_before == 1 ? 2 : 1;
  uint32_t strength_to_write = 300;
  while (static_cast<int64_t>(strength_to_write) == strength_before ||
         strength_to_write == strength_mirror_before) {
    ++strength_to_write;
  }
  if (!poq::UseFile::write_field(scene, member, level_index, level_to_write) ||
      !poq::UseFile::write_field(scene, member, strength_index, strength_to_write)) {
    std::printf("FAIL: write_field\n");
    ::DeleteFileA(copy_path.c_str());
    return 1;
  }

  constexpr int64_t kMaxSkillPoints = 32767;
  const int64_t skill_points_to_save = skill_points_before == 907 ? 901 : 907;
  const int64_t skill_point_values[] = {kMaxSkillPoints, 901, 907, skill_points_to_save};
  for (const int64_t skill_points : skill_point_values) {
    int64_t readback = 0;
    if (!poq::UseFile::write_field(scene, member, skill_points_index, skill_points) ||
        !poq::UseFile::read_field(scene, member, skill_points_index, &readback) ||
        readback != skill_points) {
      std::printf("FAIL: skill points %lld\n", static_cast<long long>(skill_points));
      ::DeleteFileA(copy_path.c_str());
      return 1;
    }
  }
  if (poq::UseFile::write_field(scene, member, skill_points_index, kMaxSkillPoints + 1)) {
    std::printf("FAIL: accepted skill points above 32767\n");
    ::DeleteFileA(copy_path.c_str());
    return 1;
  }
  if (!poq::UseFile::save(copy_path, scene, err)) {
    std::printf("FAIL save: %s\n", err.c_str());
    ::DeleteFileA(copy_path.c_str());
    return 1;
  }

  poq::UseScene reloaded;
  if (!poq::UseFile::load(copy_path, reloaded, err)) {
    std::printf("FAIL reload: %s\n", err.c_str());
    ::DeleteFileA(copy_path.c_str());
    return 1;
  }
  int64_t level_after = 0;
  int64_t strength_after = 0;
  uint32_t strength_mirror_after = 0;
  int64_t skill_points_after = 0;
  const poq::UseMember& reloaded_member = reloaded.members[0];
  const bool readback_ok =
      poq::UseFile::read_field(reloaded, reloaded_member, level_index, &level_after) &&
      poq::UseFile::read_field(reloaded, reloaded_member, strength_index, &strength_after) &&
      poq::UseFile::read_inner_dword(reloaded.root, reloaded.root.a + kStrengthMirrorOffset,
                                     &strength_mirror_after) &&
      poq::UseFile::read_field(reloaded, reloaded_member, skill_points_index, &skill_points_after);

  // 技能点仅写低两字节, 其余字段写整 DWORD。
  const size_t base = member.payload_start + member.a;
  const size_t windows[][2] = {
      {base + 0x0c, 4}, {base + 0x48, 4}, {base + kStrengthMirrorOffset, 4}, {base + 0x278, 2}};
  size_t changed = 0;
  size_t outside = 0;
  for (size_t i = 0; i < before.size() && i < reloaded.buf.size(); ++i) {
    if (before[i] == reloaded.buf[i]) continue;
    ++changed;
    bool inside = false;
    for (const auto& window : windows)
      if (i >= window[0] && i < window[0] + window[1]) inside = true;
    if (!inside) ++outside;
  }
  const bool same_size = before.size() == reloaded.buf.size();
  const bool values_ok = readback_ok && level_after == level_to_write &&
                         strength_after == static_cast<int64_t>(strength_to_write) &&
                         strength_mirror_after == strength_to_write &&
                         skill_points_after == skill_points_to_save;
  ::DeleteFileA(copy_path.c_str());
  std::printf(
      "write-test: level %lld->%lld, str %lld->%lld (mirror=%u), skill=%lld, "
      "changed=%zu, outside=%zu, size_same=%d\n",
      static_cast<long long>(level_before), static_cast<long long>(level_after),
      static_cast<long long>(strength_before), static_cast<long long>(strength_after),
      static_cast<unsigned>(strength_mirror_after), static_cast<long long>(skill_points_after),
      changed, outside, same_size ? 1 : 0);
  if (!values_ok || outside != 0 || !same_size || changed == 0) {
    std::printf("FAIL: write path\n");
    return 1;
  }
  std::printf("PASS: write path\n");
  return 0;
}

int run_write_failure_test(const char* source_path) {
  char temp_dir[MAX_PATH] = {};
  char temp_path[MAX_PATH] = {};
  const DWORD temp_length = ::GetTempPathA(MAX_PATH, temp_dir);
  if (temp_length == 0 || temp_length >= MAX_PATH ||
      ::GetTempFileNameA(temp_dir, "puf", 0, temp_path) == 0) {
    std::printf("FAIL: create write failure test copy\n");
    return 1;
  }
  const struct TempCopy {
    std::string path;
    std::string staging_path;

    ~TempCopy() {
      ::DeleteFileA(staging_path.c_str());
      ::DeleteFileA(path.c_str());
    }
  } copy{temp_path, std::string(temp_path) + ".tmp"};
  if (::CopyFileA(source_path, copy.path.c_str(), FALSE) == 0) {
    std::printf("FAIL: copy save for write failure test\n");
    return 1;
  }
  const auto staging_file_absent = [&copy] {
    return ::GetFileAttributesA(copy.staging_path.c_str()) == INVALID_FILE_ATTRIBUTES &&
           ::GetLastError() == ERROR_FILE_NOT_FOUND;
  };

  poq::UseScene edited;
  std::string err;
  int64_t original_money = 0;
  if (!poq::UseFile::load(copy.path, edited, err) ||
      !poq::UseFile::read_money(edited, &original_money) ||
      !poq::UseFile::write_money(edited, original_money == 0 ? 1 : 0)) {
    std::printf("FAIL: prepare write failure test edit: %s\n", err.c_str());
    return 1;
  }
  const std::vector<uint8_t> original_bytes = edited.buf;
  std::vector<uint8_t> expected_bytes;
  if (!poq::UseFile::serialize(edited, &expected_bytes, err) || expected_bytes == original_bytes) {
    std::printf("FAIL: encode write failure test edit: %s\n", err.c_str());
    return 1;
  }

  const struct WriteFailure {
    const char* label{};
    poq::SaveFileWriteOps ops;
  } failures[] = {
      {"short write",
       {[](const void* data, size_t size, size_t count, FILE* stream) {
          return std::fwrite(data, size, count / 2, stream);
        },
        std::fclose}},
      {"close failure",
       {std::fwrite,
        [](FILE* stream) {
          std::fclose(stream);
          return EOF;
        }}},
  };
  std::vector<uint8_t> published_bytes = original_bytes;
  poq::UseScene reloaded;
  for (const auto& failure : failures) {
    if (poq::usefile_detail::save_with_write_ops(copy.path, edited, err, &published_bytes,
                                                 failure.ops) ||
        err != "写入临时文件失败") {
      std::printf("FAIL: %s did not report a temporary file write error: %s\n", failure.label,
                  err.c_str());
      return 1;
    }
    std::vector<uint8_t> edited_bytes;
    if (!staging_file_absent() || published_bytes != original_bytes ||
        edited.buf != original_bytes || !poq::UseFile::serialize(edited, &edited_bytes, err) ||
        edited_bytes != expected_bytes || !poq::UseFile::load(copy.path, reloaded, err) ||
        reloaded.buf != original_bytes) {
      std::printf("FAIL: %s altered the save, edit, or published bytes, or left a temporary file\n",
                  failure.label);
      return 1;
    }
  }

  if (!poq::UseFile::save(copy.path, edited, err, &published_bytes) ||
      published_bytes != expected_bytes || !staging_file_absent() ||
      !poq::UseFile::load(copy.path, reloaded, err) || reloaded.buf != expected_bytes) {
    std::printf("FAIL: write retry did not publish the edit: %s\n", err.c_str());
    return 1;
  }
  std::printf("PASS: short write and close failure preserve the save and allow retry\n");
  return 0;
}

int run_identity_test(const char* source_path) {
  poq::UseScene scene;
  std::string err;
  if (!poq::UseFile::load(source_path, scene, err) || scene.members.size() < 2) {
    std::printf("FAIL: identity-test requires a save with a teammate: %s\n", err.c_str());
    return 1;
  }
  const auto original_members = scene.members;
  const auto original_bytes = scene.buf;
  const poq::UseMember target = scene.members[1];
  const poq::UseNode original_target = *poq::UseFile::node_at(scene, target.path);
  int64_t original_profession = 0;
  int64_t original_gender = 0;
  if (!poq::UseFile::read_field(scene, target, 20, &original_profession) ||
      !poq::UseFile::read_field(scene, target, 21, &original_gender)) {
    std::printf("FAIL: identity numeric fields unavailable\n");
    return 1;
  }
  const std::string renamed = "Regression member longer";
  const std::string new_alias = "新别名";
  const int64_t new_profession = original_profession == 5 ? 1 : 5;
  const int64_t new_gender = original_gender == 0 ? 1 : 0;
  if (!poq::UseFile::write_member_identity(scene, target, renamed, new_alias, err) ||
      !poq::UseFile::write_member_identity(scene, original_members[0], renamed, "", err) ||
      !poq::UseFile::write_field(scene, target, 20, new_profession) ||
      !poq::UseFile::write_field(scene, target, 21, new_gender)) {
    std::printf("FAIL: identity edit: %s\n", err.c_str());
    return 1;
  }
  const poq::UseNode& edited_target = *poq::UseFile::node_at(scene, target.path);
  uint32_t original_block_size = 0;
  uint32_t edited_block_size = 0;
  uint32_t repeated_block_size = 0;
  if (!poq::UseFile::read_inner_dword(original_target, 0, &original_block_size) ||
      !poq::UseFile::read_inner_dword(edited_target, 0, &edited_block_size) ||
      edited_block_size < 4 || edited_block_size > edited_target.payload.size() ||
      !poq::UseFile::read_inner_dword(edited_target, edited_block_size - 4, &repeated_block_size) ||
      repeated_block_size != edited_block_size ||
      edited_block_size != original_block_size - original_target.a + edited_target.a ||
      std::vector<uint8_t>(original_target.payload.begin() + original_block_size,
                           original_target.payload.end()) !=
          std::vector<uint8_t>(edited_target.payload.begin() + edited_block_size,
                               edited_target.payload.end())) {
    std::printf("FAIL: character block lengths or trailing property bytes changed\n");
    return 1;
  }
  std::vector<uint8_t> changed_bytes;
  if (!poq::UseFile::serialize(scene, &changed_bytes, err)) {
    return 1;
  }

  // A rejected second string must roll back the first string as well.
  const std::vector<std::string> rejected_strings = {std::string("embedded\0NUL", 12),
                                                     std::string("\xc0\xaf", 2), "\xf0\x9f\x98\x80",
                                                     "\xe2\x88\x92", std::string(4096, 'x')};
  for (const std::string& rejected : rejected_strings) {
    std::vector<uint8_t> after_rejection;
    if (poq::UseFile::write_member_identity(scene, target, "must roll back", rejected, err) ||
        err.empty() || !poq::UseFile::serialize(scene, &after_rejection, err) ||
        after_rejection != changed_bytes || scene.members[1].name != renamed ||
        scene.members[1].alias != new_alias) {
      std::printf("FAIL: rejected identity changed scene or metadata\n");
      return 1;
    }
  }
  if (poq::UseFile::write_field(scene, target, 20, 0) ||
      poq::UseFile::write_field(scene, target, 20, 6) ||
      poq::UseFile::write_field(scene, target, 21, -1) ||
      poq::UseFile::write_field(scene, target, 21, 2)) {
    std::printf("FAIL: invalid profession/gender accepted\n");
    return 1;
  }
  poq::UseScene reloaded;
  char temp_directory[MAX_PATH] = {};
  char temp_path[MAX_PATH] = {};
  if (::GetTempPathA(MAX_PATH, temp_directory) == 0 ||
      ::GetTempFileNameA(temp_directory, "uid", 0, temp_path) == 0) {
    std::printf("FAIL: identity-test temporary path\n");
    return 1;
  }
  std::vector<uint8_t> written_bytes;
  const bool saved = poq::UseFile::save(temp_path, scene, err, &written_bytes);
  const bool loaded = saved && poq::UseFile::load(temp_path, reloaded, err);
  ::DeleteFileA(temp_path);
  if (!loaded || written_bytes != changed_bytes ||
      reloaded.members.size() != original_members.size()) {
    std::printf("FAIL: renamed teammate lost during reload: %s\n", err.c_str());
    return 1;
  }
  for (size_t index = 0; index < original_members.size(); ++index) {
    if (reloaded.members[index].path != original_members[index].path) {
      std::printf("FAIL: identity edit changed member paths\n");
      return 1;
    }
  }
  int64_t profession = 0;
  int64_t gender = 0;
  if (reloaded.members[0].name != renamed || reloaded.members[1].name != renamed ||
      reloaded.members[1].alias != new_alias ||
      !poq::UseFile::read_field(reloaded, target, 20, &profession) ||
      profession != new_profession || !poq::UseFile::read_field(reloaded, target, 21, &gender) ||
      gender != new_gender) {
    std::printf("FAIL: duplicate names merged or numeric fields did not persist\n");
    return 1;
  }

  // Exercise the parser's exact encoded-string boundary, then shorten again.
  const std::string maximum_name(4095, 'x');
  if (!poq::UseFile::write_member_identity(reloaded, target, maximum_name, "a", err)) {
    std::printf("FAIL: maximum-length identity rejected: %s\n", err.c_str());
    return 1;
  }
  std::vector<uint8_t> maximum_bytes;
  poq::UseScene maximum_reloaded;
  if (!poq::UseFile::serialize(reloaded, &maximum_bytes, err) ||
      !poq::UseFile::load_from_buf(maximum_bytes, maximum_reloaded, err) ||
      maximum_reloaded.members.size() != original_members.size() ||
      maximum_reloaded.members[1].name != maximum_name) {
    std::printf("FAIL: maximum-length identity did not round-trip\n");
    return 1;
  }

  // Restore just the edited values. Exact file equality proves that item/child
  // bytes, source paths, unrelated fields and header bytes were all preserved.
  if (!poq::UseFile::write_member_identity(reloaded, target, original_members[1].name,
                                           original_members[1].alias, err) ||
      !poq::UseFile::write_member_identity(reloaded, original_members[0], original_members[0].name,
                                           original_members[0].alias, err) ||
      !poq::UseFile::write_field(reloaded, target, 20, original_profession) ||
      !poq::UseFile::write_field(reloaded, target, 21, original_gender)) {
    std::printf("FAIL: restoring identity\n");
    return 1;
  }
  std::vector<uint8_t> restored_bytes;
  if (!poq::UseFile::serialize(reloaded, &restored_bytes, err) ||
      restored_bytes != original_bytes) {
    std::printf("FAIL: unrelated bytes changed during identity edits\n");
    return 1;
  }
  std::printf(
      "PASS: identity lengths, GBK rejection, duplicate names, stable paths, "
      "profession/gender persistence and exact unrelated-byte preservation\n");
  return 0;
}

int run_combat_test(const char* source_path) {
  struct CombatFieldCase {
    const char* key;
    size_t result_offset;
    size_t base_offset;
  };
  // Independent offsets from the recorded two-location game experiment.
  constexpr CombatFieldCase cases[] = {
      {"attack_min", 0x64, 0x2bc},       {"attack_max", 0x68, 0x2c0},
      {"metal_attack_min", 0x6c, 0x2c4}, {"metal_attack_max", 0x70, 0x2c8},
      {"wood_attack_min", 0x74, 0x2cc},  {"wood_attack_max", 0x78, 0x2d0},
      {"water_attack_min", 0x7c, 0x2d4}, {"water_attack_max", 0x80, 0x2d8},
      {"fire_attack_min", 0x84, 0x2dc},  {"fire_attack_max", 0x88, 0x2e0},
      {"earth_attack_min", 0x8c, 0x2e4}, {"earth_attack_max", 0x90, 0x2e8},
      {"defense", 0x94, 0x2ec},          {"metal_defense", 0x98, 0x2f0},
      {"wood_defense", 0x9c, 0x2f4},     {"water_defense", 0xa0, 0x2f8},
      {"fire_defense", 0xa4, 0x2fc},     {"earth_defense", 0xa8, 0x300},
  };
  poq::UseScene scene;
  std::string error;
  if (!poq::UseFile::load(source_path, scene, error) || scene.members.size() < 2) {
    std::printf("FAIL: combat-test requires a save with a teammate: %s\n", error.c_str());
    return 1;
  }
  const auto& definitions = poq::UseFile::field_defs();
  std::vector<size_t> field_indices;
  for (const auto& field_case : cases) {
    const auto definition = std::find_if(
        definitions.begin(), definitions.end(),
        [&](const poq::UseFieldDef& field) { return std::strcmp(field.key, field_case.key) == 0; });
    if (definition == definitions.end()) {
      std::printf("FAIL: missing combat field %s\n", field_case.key);
      return 1;
    }
    field_indices.push_back(static_cast<size_t>(definition - definitions.begin()));
  }
  constexpr size_t member_count = 2;
  std::vector<std::vector<uint8_t>> original_payloads;
  for (size_t member_index = 0; member_index < member_count; ++member_index) {
    const auto& member = scene.members[member_index];
    auto* node = poq::UseFile::node_at(scene, member.path);
    if (node == nullptr) {
      return 1;
    }
    original_payloads.push_back(node->payload);
    for (size_t field_index = 0; field_index < field_indices.size(); ++field_index) {
      const auto& field_case = cases[field_index];
      const int64_t value = (field_index < 12 ? 100 : 70000) +
                            static_cast<int64_t>(field_index * 19 + member_index * 300);
      if (!poq::UseFile::write_field(scene, member, field_indices[field_index], value)) {
        std::printf("FAIL: combat write %s\n", field_case.key);
        return 1;
      }
      for (size_t relative : {field_case.result_offset, field_case.base_offset}) {
        const size_t offset = node->a + relative;
        uint32_t decoded = 0;
        if (!poq::UseFile::read_inner_dword(*node, offset, &decoded) || decoded != value) {
          std::printf("FAIL: combat dual position %s\n", field_case.key);
          return 1;
        }
      }
      const auto before_invalid = node->payload;
      if (poq::UseFile::write_field(scene, member, field_indices[field_index], -1) ||
          poq::UseFile::write_field(scene, member, field_indices[field_index],
                                    field_index < 12 ? 10000 : 100000) ||
          node->payload != before_invalid) {
        std::printf("FAIL: combat bounds %s\n", field_case.key);
        return 1;
      }
    }
    auto normalized = node->payload;
    for (const auto& field_case : cases) {
      for (size_t relative : {field_case.result_offset, field_case.base_offset}) {
        const auto offset = static_cast<ptrdiff_t>(node->a + relative);
        std::copy_n(original_payloads.back().begin() + offset, 4, normalized.begin() + offset);
      }
    }
    if (normalized != original_payloads.back()) {
      std::printf("FAIL: combat edit changed unrelated payload bytes\n");
      return 1;
    }
  }
  std::vector<uint8_t> encoded;
  poq::UseScene reloaded;
  if (!poq::UseFile::serialize(scene, &encoded, error) || encoded.size() != scene.buf.size() ||
      !poq::UseFile::load_from_buf(encoded, reloaded, error) ||
      reloaded.members.size() != scene.members.size()) {
    std::printf("FAIL: combat serialization: %s\n", error.c_str());
    return 1;
  }
  for (size_t member_index = 0; member_index < member_count; ++member_index) {
    for (size_t field_index = 0; field_index < field_indices.size(); ++field_index) {
      const int64_t expected = (field_index < 12 ? 100 : 70000) +
                               static_cast<int64_t>(field_index * 19 + member_index * 300);
      int64_t actual = 0;
      if (reloaded.members[member_index].path != scene.members[member_index].path ||
          !poq::UseFile::read_field(reloaded, reloaded.members[member_index],
                                    field_indices[field_index], &actual) ||
          actual != expected) {
        std::printf("FAIL: combat values or selection changed after round-trip\n");
        return 1;
      }
    }
    poq::UseFile::node_at(scene, scene.members[member_index].path)->payload =
        original_payloads[member_index];
  }
  if (!poq::UseFile::serialize(scene, &encoded, error) || encoded != scene.buf) {
    std::printf("FAIL: combat edit changed unrelated file data\n");
    return 1;
  }
  std::printf(
      "PASS: 18 combat fields x 2 members, dual positions, bounds, "
      "round-trip and exact unrelated-byte preservation\n");
  return 0;
}

int run_structure_test(const char* source_path) {
  poq::UseScene scene;
  std::string err;
  if (!poq::UseFile::load(source_path, scene, err)) {
    std::printf("FAIL load: %s\n", err.c_str());
    return 1;
  }
  std::vector<uint8_t> encoded;
  if (!poq::UseFile::serialize(scene, &encoded, err) || encoded != scene.buf) {
    std::printf("FAIL: unchanged scene round-trip: %s\n", err.c_str());
    return 1;
  }
  if (scene.root.group_counts.empty()) {
    std::printf("FAIL: root has no child groups\n");
    return 1;
  }
  ++scene.root.group_counts[0];
  if (poq::UseFile::serialize(scene, &encoded, err) || err.empty()) {
    std::printf("FAIL: mismatched child count accepted\n");
    return 1;
  }
  --scene.root.group_counts[0];
  scene.root.group_counts.pop_back();
  err.clear();
  if (poq::UseFile::serialize(scene, &encoded, err) || err.empty()) {
    std::printf("FAIL: missing child group accepted\n");
    return 1;
  }
  std::printf("PASS: unchanged round-trip and malformed tree rejection\n");
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2 || argc > 3) {
    std::printf(
        "usage: UseCheck <use file> "
        "[--write-test|--item-test|--backup-test|--structure-test|--identity-test|--combat-test]"
        "\n");
    return 2;
  }
  if (argc == 3 && std::strcmp(argv[2], "--write-test") == 0) {
    if (run_write_failure_test(argv[1]) != 0) {
      return 1;
    }
    return run_write_test(argv[1]);
  }
  if (argc == 3 && std::strcmp(argv[2], "--item-test") == 0) {
    return run_item_test(argv[1]);
  }
  if (argc == 3 && std::strcmp(argv[2], "--backup-test") == 0) {
    return run_backup_test(argv[1]);
  }
  if (argc == 3 && std::strcmp(argv[2], "--structure-test") == 0) {
    return run_structure_test(argv[1]);
  }
  if (argc == 3 && std::strcmp(argv[2], "--identity-test") == 0) {
    return run_identity_test(argv[1]);
  }
  if (argc == 3 && std::strcmp(argv[2], "--combat-test") == 0) {
    return run_combat_test(argv[1]);
  }
  poq::UseScene scene;
  std::string err;
  if (!poq::UseFile::load(argv[1], scene, err)) {
    std::printf("FAIL: %s\n", err.c_str());
    return 1;
  }
  std::printf("OK members=%zu\n", scene.members.size());
  for (const auto& m : scene.members) {
    std::printf("  %s (%s) kind=%d payload=%zu len=%u a=%zu", m.name.c_str(), m.alias.c_str(),
                m.kind, m.payload_start, m.payload_len, m.a);
    // 顺带验证每个队员都能按同一套偏移读出字段。
    int64_t level = 0, hp_max = 0, strength = 0;
    const bool readable = poq::UseFile::read_field(scene, m, 2, &level) &&
                          poq::UseFile::read_field(scene, m, 4, &hp_max) &&
                          poq::UseFile::read_field(scene, m, 6, &strength);
    if (readable)
      std::printf(" lv=%lld hp=%lld str=%lld\n", (long long)level, (long long)hp_max,
                  (long long)strength);
    else
      std::printf(" fields=N/A\n");
  }
  if (!scene.members.empty()) {
    int64_t money = 0, level = 0, hp = 0, str = 0;
    poq::UseFile::read_money(scene, &money);
    poq::UseFile::read_field(scene, scene.members[0], 2, &level);
    poq::UseFile::read_field(scene, scene.members[0], 4, &hp);
    poq::UseFile::read_field(scene, scene.members[0], 6, &str);
    std::printf("money=%lld level=%lld hp=%lld str=%lld\n", (long long)money, (long long)level,
                (long long)hp, (long long)str);
  }
  return 0;
}
