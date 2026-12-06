// 「存档修改」(.use 存档) Tab —— 队伍人物属性界面 + 解析 + 定点写回。
// 人物身份与下拉显示快照分离; 双位置字段(生命/精气上限、六项基础属性)同步写两处。

#include <algorithm>
#include <cfloat>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "imgui.h"

#include "Core/Characters.h"
#include "Core/FileBackup.h"
#include "Core/UseFile.h"
#include "UI/ApiChar.h"
#include "UI/ApiSave.h"
#include "UI/App.h"
#include "UI/AppSaveState.h"
#include "UI/TabSaveItemDetail.h"
#include "UI/UiBackupClose.h"
#include "UI/UiText.h"

namespace poq {

namespace {

// FNV-1a 64 位哈希(用于检测存档在打开后是否被游戏重写)。
uint64_t fnv1a64(const std::vector<uint8_t>& data) {
  uint64_t hash = 1469598103934665603ull;
  for (uint8_t byte : data) {
    hash ^= byte;
    hash *= 1099511628211ull;
  }
  return hash;
}

bool read_disk_bytes(const std::string& path, std::vector<uint8_t>* out) {
  FILE* fp = nullptr;
  if (fopen_s(&fp, path.c_str(), "rb") != 0 || !fp) return false;
  fseek(fp, 0, SEEK_END);
  const long sz = ftell(fp);
  fseek(fp, 0, SEEK_SET);
  if (sz <= 0) {
    fclose(fp);
    return false;
  }
  out->resize(static_cast<size_t>(sz));
  const bool ok = fread(out->data(), 1, out->size(), fp) == out->size();
  fclose(fp);
  return ok;
}

std::wstring file_name_of(const std::wstring& path) {
  const size_t slash = path.find_last_of(L"\\/");
  return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

// Display order is independent of the field indices used by the save format.
struct SavedMemberRow {
  std::string_view field_key;
  const char* label;
  std::string_view second_key = {};
};

constexpr SavedMemberRow kMemberRows[] = {
    {"profession", "职业（谨慎修改）"},
    {"gender", "性别（谨慎修改）"},
    {"level", "等级"},
    {"exp", "经验（当前 / 升级）", "exp_next"},
    {"reputation", "声望"},
    {"hp_max", "生命上限"},
    {"sp_max", "精气上限"},
    {"str", "力量"},
    {"con", "体质"},
    {"agi", "敏捷"},
    {"per", "悟性"},
    {"cha", "魅力"},
    {"int", "智慧"},
    {"attr_points", "剩余属性点"},
    {"skill_points", "剩余技能点"},
    {"attack_min", "普通攻击（下限 / 上限）", "attack_max"},
    {"metal_attack_min", "金攻击（下限 / 上限）", "metal_attack_max"},
    {"wood_attack_min", "木攻击（下限 / 上限）", "wood_attack_max"},
    {"water_attack_min", "水攻击（下限 / 上限）", "water_attack_max"},
    {"fire_attack_min", "火攻击（下限 / 上限）", "fire_attack_max"},
    {"earth_attack_min", "土攻击（下限 / 上限）", "earth_attack_max"},
    {"defense", "普通防御"},
    {"metal_defense", "金防御"},
    {"wood_defense", "木防御"},
    {"water_defense", "水防御"},
    {"fire_defense", "火防御"},
    {"earth_defense", "土防御"},
    {"dodge", "闪避率"},
    {"hit", "命中率"},
    {"sight", "视野（迷雾去除）"},
    {"move_speed", "移动速度"},
    {"atk_speed", "攻击速度"},
    {"max_burden", "最大负重"},
};

// 当前下拉选中项对应的成员记录; 未打开或列表为空返回 nullptr。
const UseMember* current_member(App& app) {
  AppSaveState& save = app.save_state();
  if (!save.loaded || !save.scene) return nullptr;
  if (save.member_selected < 0 ||
      static_cast<size_t>(save.member_selected) >= save.scene->members.size())
    return nullptr;
  return &save.scene->members[static_cast<size_t>(save.member_selected)];
}

// Snapshot labels only when opening or reloading a file, never after our edits.
void rebuild_member_list(App& app) {
  AppSaveState& save = app.save_state();
  save.member_names.clear();
  if (!save.scene) return;
  for (const UseMember& member : save.scene->members) {
    save.member_names.push_back(member.name + " (" + member.alias + ")");
  }
  if (save.member_selected >= static_cast<int>(save.member_names.size())) save.member_selected = 0;
}

std::optional<size_t> find_saved_field_index(std::string_view key);

std::string validate_saved_attack_ranges(const AppSaveState& save) {
  for (const auto& row : kMemberRows) {
    if (row.second_key.empty() || row.field_key == "exp") {
      continue;
    }
    const auto lower_index = find_saved_field_index(row.field_key);
    const auto upper_index = find_saved_field_index(row.second_key);
    if (!lower_index || !upper_index || *lower_index >= save.member_fields.size() ||
        *upper_index >= save.member_fields.size()) {
      continue;
    }
    const auto& lower = save.member_fields[*lower_index];
    const auto& upper = save.member_fields[*upper_index];
    if ((lower.dirty || upper.dirty) && lower.value > upper.value) {
      return std::string(row.label) + ":下限不能大于上限";
    }
  }
  return "";
}

// 把尚未应用的编辑写进 scene 缓冲(不改磁盘)。返回失败提示。
// 金钱固定写在队长身上, 与当前选中谁无关, 所以放在成员判断之前。
std::string flush_pending(App& app) {
  AppSaveState& save = app.save_state();
  if (!save.loaded || !save.scene) return "";
  const std::string invalid_range = validate_saved_attack_ranges(save);
  if (!invalid_range.empty()) {
    return invalid_range;
  }
  const std::string invalid_item_identity = save_item::flush_item_identity(app);
  if (!invalid_item_identity.empty()) {
    return invalid_item_identity;
  }
  size_t pending = 0;
  if (save.money_dirty) {
    if (!UseFile::write_money(*save.scene, save.money)) return "金钱写入内存缓冲失败";
    save.money_dirty = false;
    ++pending;
  }
  const UseMember* member = current_member(app);
  if (member != nullptr) {
    const UseMember target = *member;
    if (save.member_identity_dirty) {
      if (trim(save.member_name_buf).empty()) {
        return "姓名不能为空";
      }
      std::string error;
      if (!UseFile::write_member_identity(*save.scene, target, save.member_name_buf,
                                          save.member_alias_buf, error)) {
        return "姓名或别名写入失败: " + error;
      }
      save.member_identity_dirty = false;
      ++pending;
    }
    for (size_t field_index = 0; field_index < save.member_fields.size(); ++field_index) {
      SaveMemberField& field = save.member_fields[field_index];
      if (!field.dirty) {
        continue;
      }
      if (!UseFile::write_field(*save.scene, target, field_index, field.value)) {
        return "字段写入内存缓冲失败(该人物的记录里没有这个字段)";
      }
      field.dirty = false;
      ++pending;
    }
  }
  if (pending > 0) save.note = "已把编辑写入内存缓冲(未落盘)。";
  return "";
}

// 把某个成员的字段值读入 UI 缓冲。
void load_member_values(App& app) {
  AppSaveState& save = app.save_state();
  save.member_identity_loaded = false;
  save.member_identity_dirty = false;
  save.member_name_buf[0] = '\0';
  save.member_alias_buf[0] = '\0';
  if (!save.loaded || !save.scene) {
    return;
  }
  const UseMember* member = current_member(app);
  if (member != nullptr) {
    const UseNode* node = UseFile::node_at(*save.scene, member->path);
    if (node != nullptr && node->name.size() < sizeof(save.member_name_buf) &&
        node->alias.size() < sizeof(save.member_alias_buf)) {
      std::snprintf(save.member_name_buf, sizeof(save.member_name_buf), "%s", node->name.c_str());
      std::snprintf(save.member_alias_buf, sizeof(save.member_alias_buf), "%s",
                    node->alias.c_str());
      save.member_identity_loaded = true;
    }
    for (size_t field_index = 0; field_index < save.member_fields.size(); ++field_index) {
      SaveMemberField& field = save.member_fields[field_index];
      int64_t field_value = 0;
      if (UseFile::read_field(*save.scene, *member, field_index, &field_value)) {
        field.value = field_value;
      }
      field.dirty = false;
    }
  }
  int64_t money = 0;
  if (UseFile::read_money(*save.scene, &money)) {
    save.money = money;
  }
  save.money_dirty = false;
}

}  // namespace

void save_on_open(App& app) {
  std::string sel = open_game_file_dialog(app, GameDirectory::Use,
                                          L"use 存档 (*.use)\0*.use\0所有文件 (*)\0*.*\0\0");
  if (sel.empty()) return;
  AppSaveState& save = app.save_state();
  std::string err;
  UseScene parsed;
  if (!UseFile::load(sel, parsed, err)) {
    save.save_path.clear();
    save.loaded = false;
    save.scene.reset();
    save.read_scene.reset();
    save.item_snapshots.clear();
    save.note = "解析失败:" + err;
    app.set_status("use 存档解析失败:" + err);
    return;
  }
  // 打开即备份: 统一走 FileBackup(原文件名含后缀 + .YYYYMMDDHHMMSS.bak)。
  const std::wstring wide_source = utf8_to_wide(sel);
  std::wstring backup_path;
  if (FileBackup::create_backup(wide_source, &backup_path)) {
    track_backup(wide_source, backup_path);
  }
  save.save_path = sel;
  save.loaded = true;
  save.scene = std::make_unique<UseScene>(std::move(parsed));
  save.read_scene = std::make_unique<UseScene>(*save.scene);
  ++save.read_generation;
  save.item_snapshots.clear();
  save.member_selected = 0;
  save.member_fields.resize(UseFile::field_defs().size());
  rebuild_member_list(app);
  load_member_values(app);
  save.item_slots.clear();
  save.item_warnings.clear();
  save.item_affix_groups.clear();
  save.item_member = -1;
  save.item_child = -1;
  save.item_loaded = false;
  save.item_note.clear();
  save_rebuild_item_lists(app);
  // 基准必须取"这次成功解析的那份字节": 若在解析与再读之间游戏重存, 从这里重新读
  // 磁盘会得到新内容, 而 scene 仍是旧内容, 两者的哈希会配错(后续误判外部更新)。
  save.opened_hash = fnv1a64(save.scene->buf);
  save.note = "已打开并解析: " + std::to_string(save.scene->members.size()) + " 名队伍成员。";
  if (backup_path.empty()) {
    save.note += "备份失败(请确认存档目录可写)。";
    app.set_status("已打开 use 存档: " + sel + " — 备份失败");
  } else {
    const std::string backup_name = wide_to_utf8(file_name_of(backup_path));
    save.note += "已备份 " + backup_name + "。";
    app.set_status("已打开 use 存档: " + sel + "(备份 " + backup_name + ")");
  }
}

void save_on_read(App& app) {
  AppSaveState& save = app.save_state();
  if (!save.loaded || save.save_path.empty()) {
    app.set_status("请先打开 use 存档。");
    return;
  }
  UseScene parsed;
  std::string error;
  if (!UseFile::load(save.save_path, parsed, error)) {
    save.note = "读取失败，保留上次读取和编辑: " + error;
    app.set_status(save.note);
    return;
  }

  // Preserve labels only for the same object path and immutable source template.
  const auto previous_labels = save.member_names;
  const UseMember* previous_member = current_member(app);
  const auto previous_path =
      previous_member != nullptr ? previous_member->path : std::vector<int>{};
  auto previous_scene = std::move(save.read_scene);
  save.scene = std::make_unique<UseScene>(std::move(parsed));
  save.read_scene = std::make_unique<UseScene>(*save.scene);
  ++save.read_generation;
  save.opened_hash = fnv1a64(save.scene->buf);
  save.member_selected = 0;
  rebuild_member_list(app);
  if (previous_scene != nullptr) {
    for (size_t member_index = 0; member_index < save.scene->members.size(); ++member_index) {
      const auto& member = save.scene->members[member_index];
      const auto previous =
          std::find_if(previous_scene->members.begin(), previous_scene->members.end(),
                       [&](const UseMember& candidate) { return candidate.path == member.path; });
      if (previous == previous_scene->members.end()) {
        continue;
      }
      const UseNode* before = UseFile::node_at(*previous_scene, previous->path);
      const UseNode* after = UseFile::node_at(*save.scene, member.path);
      std::string before_source;
      std::string after_source;
      size_t next = 0;
      const size_t previous_index = static_cast<size_t>(previous - previous_scene->members.begin());
      if (before != nullptr && after != nullptr && before->kind == after->kind &&
          UseFile::read_inner_string(*before, 4, &before_source, &next) &&
          UseFile::read_inner_string(*after, 4, &after_source, &next) &&
          before_source == after_source && previous_index < previous_labels.size()) {
        save.member_names[member_index] = previous_labels[previous_index];
        if (member.path == previous_path) {
          save.member_selected = static_cast<int>(member_index);
        }
      }
    }
  }
  save.member_fields.resize(UseFile::field_defs().size());
  load_member_values(app);
  save.item_snapshots.clear();
  save.item_loaded = false;
  save.item_affix_groups.clear();
  save_item::rebuild_item_slots(app, true);
  save.note = "已从磁盘重新读取人物和道具；当前属性值已刷新，目标值已重置。";
  save.item_note = save.note;
  app.set_status(save.note);
}

void save_on_apply(App& app) {
  AppSaveState& save = app.save_state();
  if (!save.loaded || !save.scene) {
    app.set_status("请先打开并读取 use 存档。");
    return;
  }
  // External changes require an explicit read; saving never replaces the read snapshot.
  std::vector<uint8_t> disk;
  if (!read_disk_bytes(save.save_path, &disk)) {
    save.note = "保存失败: 无法重新读取磁盘存档。";
    app.set_status("保存失败: 无法重新读取磁盘存档。");
    return;
  }
  if (fnv1a64(disk) != save.opened_hash) {
    save.note = "存档已被外部改动，本次未保存；请点击“读取属性”重新加载后再编辑。";
    save.item_note = save.note;
    app.set_status(save.note);
    return;
  }
  // 先落内存缓冲, 再结构复验, 最后原子替换。
  const std::string failed = flush_pending(app);
  if (!failed.empty()) {
    save.note = failed;
    app.set_status("保存失败:" + failed);
    return;
  }
  std::string err;
  std::vector<uint8_t> saved_bytes;
  if (!UseFile::save(save.save_path, *save.scene, err, &saved_bytes)) {
    save.note = "保存失败:" + err;
    app.set_status("保存失败:" + err);
    return;
  }
  // 基准直接取"本次成功写出的字节": 再从磁盘重读的话, 重读窗口内若游戏重存,
  // 就会把新内容当成已看过, 下次应用不再触发重载提示。
  save.opened_hash = fnv1a64(saved_bytes);
  save.scene->buf = std::move(saved_bytes);
  load_member_values(app);  // Targets track the saved buffer; the read snapshot stays unchanged.
  save.item_loaded = false;
  save.item_affix_groups.clear();
  save_item::rebuild_item_slots(app, true);
  save.note = "已写盘，当前属性值保留上次读取结果；点击“读取属性”查看保存后的文件值。";
  save.item_note = save.note;
  app.set_status("use 存档已保存: " + save.save_path);
}

namespace {

void render_saved_identity_row(AppSaveState& save, const char* label, const std::string* value,
                               char* buffer, size_t buffer_size) {
  ImGui::PushID(label);
  ImGui::TableNextRow();
  ImGui::TableNextColumn();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(label);
  ImGui::TableNextColumn();
  ImGui::AlignTextToFramePadding();
  if (value != nullptr) {
    ImGui::TextUnformatted(value->empty() ? "（空）" : value->c_str());
  } else {
    ImGui::TextDisabled("未读取");
  }
  ImGui::TableNextColumn();
  if (value != nullptr && save.member_identity_loaded) {
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputText("##value", buffer, buffer_size)) {
      save.member_identity_dirty = true;
    }
  } else {
    ImGui::TextDisabled(value != nullptr ? "文本过长，无法编辑" : "未读取");
  }
  ImGui::PopID();
}

void render_saved_money_row(AppSaveState& save) {
  constexpr int64_t step = 1;
  constexpr int64_t step_fast = 100;
  int64_t current_value = 0;
  const bool loaded =
      save.loaded && save.read_scene && UseFile::read_money(*save.read_scene, &current_value);
  ImGui::TableNextRow();
  ImGui::TableNextColumn();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("金钱（扶苏）");
  ImGui::TableNextColumn();
  ImGui::AlignTextToFramePadding();
  if (loaded) {
    ImGui::Text("%lld", static_cast<long long>(current_value));
  } else {
    ImGui::TextDisabled(save.loaded ? "读取失败" : "未读取");
  }
  ImGui::TableNextColumn();
  if (loaded) {
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputScalar("##savemoney", ImGuiDataType_S64, &save.money, &step, &step_fast)) {
      save.money = std::clamp(save.money, int64_t{0}, int64_t{9999999});
      save.money_dirty = true;
    }
  } else {
    ImGui::TextDisabled("未读取");
  }
}

std::optional<size_t> find_saved_field_index(std::string_view key) {
  const auto& definitions = UseFile::field_defs();
  const auto definition =
      std::find_if(definitions.begin(), definitions.end(),
                   [key](const UseFieldDef& field) { return key == field.key; });
  if (definition == definitions.end()) {
    return std::nullopt;
  }
  return static_cast<size_t>(definition - definitions.begin());
}

const CharFieldCfg* saved_enum_field(std::string_view key) {
  const std::string_view label = key == "profession" ? "职业" : key == "gender" ? "性别" : "";
  if (label.empty()) {
    return nullptr;
  }
  for (const auto& field : char_fields()) {
    if (field.label == label) {
      return &field;
    }
  }
  return nullptr;
}

void render_saved_field_editor(AppSaveState& save, size_t field_index, float width = -FLT_MIN) {
  constexpr int64_t step = 1;
  constexpr int64_t step_fast = 100;
  const auto& definition = UseFile::field_defs()[field_index];
  SaveMemberField& field = save.member_fields[field_index];
  ImGui::PushID(static_cast<int>(field_index));
  ImGui::SetNextItemWidth(width);
  if (const auto* enum_field = saved_enum_field(definition.key); enum_field != nullptr) {
    const auto current = enum_field->enum_map.find(static_cast<int>(field.value));
    const std::string preview = current != enum_field->enum_map.end()
                                    ? current->second
                                    : "未映射值 " + std::to_string(field.value);
    if (ImGui::BeginCombo("##value", preview.c_str())) {
      for (const auto& choice : enum_field->enum_map) {
        if (ImGui::Selectable(choice.second.c_str(), field.value == choice.first)) {
          field.value = choice.first;
          field.dirty = true;
        }
      }
      ImGui::EndCombo();
    }
  } else if (ImGui::InputScalar("##value", ImGuiDataType_S64, &field.value, &step, &step_fast)) {
    field.value = std::clamp(field.value, definition.min, definition.max);
    field.dirty = true;
  }
  ImGui::PopID();
}

void render_saved_member_row(AppSaveState& save, const UseMember* member,
                             const SavedMemberRow& row) {
  const auto field_index = find_saved_field_index(row.field_key);
  if (!field_index) {
    return;
  }
  const bool paired = !row.second_key.empty();
  const auto second_index = paired ? find_saved_field_index(row.second_key) : std::nullopt;
  int64_t current_value = 0;
  int64_t second_value = 0;
  const bool loaded =
      member != nullptr && save.read_scene && *field_index < save.member_fields.size() &&
      UseFile::read_field(*save.read_scene, *member, *field_index, &current_value) &&
      (!paired || (second_index && *second_index < save.member_fields.size() &&
                   UseFile::read_field(*save.read_scene, *member, *second_index, &second_value)));
  ImGui::PushID(static_cast<int>(*field_index));
  ImGui::TableNextRow();
  ImGui::TableNextColumn();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(row.label);
  ImGui::TableNextColumn();
  ImGui::AlignTextToFramePadding();
  if (loaded) {
    if (paired) {
      const std::string text = std::to_string(current_value) + " / " + std::to_string(second_value);
      ImGui::TextUnformatted(text.c_str());
    } else if (const auto* enum_field = saved_enum_field(row.field_key); enum_field != nullptr) {
      const auto current = enum_field->enum_map.find(static_cast<int>(current_value));
      const std::string text =
          (current != enum_field->enum_map.end() ? current->second : "未映射值") + "（" +
          std::to_string(current_value) + "）";
      ImGui::TextUnformatted(text.c_str());
    } else {
      ImGui::Text("%lld", static_cast<long long>(current_value));
    }
  } else {
    ImGui::TextDisabled(save.loaded ? "读取失败" : "未读取");
  }
  ImGui::TableNextColumn();
  if (loaded) {
    if (paired) {
      const float spacing = ImGui::GetStyle().ItemSpacing.x;
      const float input_width =
          (ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize("/").x - spacing * 2) * 0.5f;
      const float minimum_input_width =
          ImGui::CalcTextSize("000000").x + ImGui::GetStyle().FramePadding.x * 2 +
          (ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x) * 2;
      if (input_width >= minimum_input_width) {
        render_saved_field_editor(save, *field_index, input_width);
        ImGui::SameLine();
        ImGui::TextUnformatted("/");
        ImGui::SameLine();
        render_saved_field_editor(save, *second_index, input_width);
      } else {
        // Stack paired values when the step buttons would crowd out the editable text.
        render_saved_field_editor(save, *field_index);
        render_saved_field_editor(save, *second_index);
      }
    } else {
      render_saved_field_editor(save, *field_index);
    }
  } else {
    ImGui::TextDisabled("未读取");
  }
  ImGui::PopID();
}

void render_person_panel(App& app) {
  AppSaveState& save = app.save_state();
  ImGui::BeginDisabled(!save.loaded || !save.scene);
  if (ImGui::Button("应用人物数值")) {
    save_on_apply(app);
  }
  ImGui::EndDisabled();

  // Applying may replace the parsed scene; acquire its member only afterwards.
  const UseMember* member = current_member(app);
  const UseNode* identity = member != nullptr && save.read_scene
                                ? UseFile::node_at(*save.read_scene, member->path)
                                : nullptr;
  if (!save.loaded) {
    ImGui::TextDisabled("打开 .use 存档后显示字段。");
  } else if (member == nullptr) {
    ImGui::TextDisabled("未解析到队伍成员。");
  }

  const float footer_height =
      ImGui::GetTextLineHeightWithSpacing() * 2 + ImGui::GetStyle().ItemSpacing.y * 2;
  const float table_height =
      (std::max)(ImGui::GetFrameHeight() * 4, ImGui::GetContentRegionAvail().y - footer_height);
  const ImGuiTableFlags table_flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                      ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable |
                                      ImGuiTableFlags_SizingStretchProp;
  if (ImGui::BeginTable("save_character_attributes", 3, table_flags,
                        ImVec2(-FLT_MIN, table_height))) {
    ImGui::TableSetupColumn("属性", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 13);
    ImGui::TableSetupColumn("当前属性值", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableSetupColumn("目标属性值", ImGuiTableColumnFlags_WidthStretch, 1.2f);
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableHeadersRow();
    ImGui::PushID(save.member_selected);
    ImGui::PushID(std::to_string(save.read_generation).c_str());
    render_saved_money_row(save);
    render_saved_identity_row(save, "姓名（谨慎修改）",
                              identity != nullptr ? &identity->name : nullptr, save.member_name_buf,
                              sizeof(save.member_name_buf));
    render_saved_identity_row(save, "别名（谨慎修改）",
                              identity != nullptr ? &identity->alias : nullptr,
                              save.member_alias_buf, sizeof(save.member_alias_buf));
    for (const auto& row : kMemberRows) {
      render_saved_member_row(save, member, row);
    }
    ImGui::PopID();
    ImGui::PopID();
    ImGui::EndTable();
  }
  ImGui::TextDisabled("当前属性值为上次主动读取的快照；编辑或保存不刷新，点击“读取属性”更新。");
  ImGui::TextDisabled(
      "人物选择框保留打开时的显示文字；移动速度、攻击速度等数值可能被游戏重新计算。");
}

}  // namespace

void render_save_tab(App& app) {
  AppSaveState& save = app.save_state();

  // ---- 顶栏: 打开存档(写盘按钮在各自子页里) ----
  if (ImGui::Button("打开use存档")) {
    save_on_open(app);
  }
  ImGui::SameLine();
  ImGui::BeginDisabled(!save.loaded);
  if (ImGui::Button("读取属性")) {
    save_on_read(app);
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip(
        "从磁盘重新读取整份 use，刷新人物和道具快照及目标值。\n未保存的编辑会被丢弃。");
  }
  if (save.save_path.empty()) {
    ImGui::TextDisabled("尚未打开存档(游戏目录 System\\user\\player_XX.use)");
  } else {
    ImGui::TextDisabled("%s", save.save_path.c_str());
  }

  // ---- 人物/队友 下拉 ----
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("人物/队友:");
  ImGui::SameLine();
  const char* preview = "（未读取）";
  if (save.loaded && save.member_selected >= 0 &&
      static_cast<size_t>(save.member_selected) < save.member_names.size()) {
    preview = save.member_names[static_cast<size_t>(save.member_selected)].c_str();
  }
  ImGui::SetNextItemWidth(320);
  ImGui::BeginDisabled(!save.loaded);
  if (ImGui::BeginCombo("##savemember", preview)) {
    for (int i = 0; i < static_cast<int>(save.member_names.size()); ++i) {
      std::string label = save.member_names[static_cast<size_t>(i)] + "##sm" + std::to_string(i);
      if (ImGui::Selectable(label.c_str(), i == save.member_selected)) {
        if (i != save.member_selected) {
          const std::string failed = flush_pending(app);
          if (!failed.empty()) {
            save.note = failed;
          } else {
            save.member_selected = i;
            load_member_values(app);
            save_rebuild_item_lists(app);
          }
        }
      }
    }
    ImGui::EndCombo();
  }
  ImGui::EndDisabled();
  if (!save.note.empty()) {
    ImGui::SameLine();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", save.note.c_str());
    ImGui::PopTextWrapPos();
  }

  // ---- 子 Tab: 人物修改 / 道具修改 ----
  ImGui::Separator();
  if (ImGui::BeginTabBar("##savesubtabs")) {
    if (ImGui::BeginTabItem("人物修改")) {
      render_person_panel(app);
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("道具修改")) {
      render_save_item_tab(app);
      ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
  }
}

}  // namespace poq
