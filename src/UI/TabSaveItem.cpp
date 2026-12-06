// 「use存档修改」道具子页: 读取所选队员的背包/快捷栏/装备物品, 编辑固定字段
// 与尾部数值词条(含镶嵌宝石子对象)。所有编辑先落到内存对象树, 由
// 「应用到use存档」统一重编码写盘; 不调用游戏进程, 也不修改 G_Info 文本。

#include <algorithm>
#include <cfloat>
#include <optional>
#include <string>
#include <vector>

#include "imgui.h"

#include "Core/ItemData.h"
#include "Core/UseItem.h"
#include "UI/ApiSave.h"
#include "UI/App.h"
#include "UI/AppSaveState.h"
#include "UI/TabSaveItemDetail.h"
#include "UI/UiAffixColor.h"
#include "UI/UiText.h"

namespace poq {

namespace {

const std::vector<uint32_t>& attr_ids() {
  static const std::vector<uint32_t> ids = [] {
    std::vector<uint32_t> values;
    for (const auto& kv : ItemData::attr_names()) values.push_back(kv.first);
    return values;
  }();
  return ids;
}

const std::vector<const char*>& attr_labels() {
  // 先保存字符串本体, 再缓存 c_str() 指针, 避免指向临时 std::string。
  static const std::vector<std::string> storage = [] {
    std::vector<std::string> values;
    for (const auto& kv : ItemData::attr_names())
      values.push_back(ItemData::attr_display(kv.first));
    return values;
  }();
  static const std::vector<const char*> labels = [] {
    std::vector<const char*> values;
    for (const std::string& text : storage) values.push_back(text.c_str());
    return values;
  }();
  return labels;
}

const std::vector<const char*>& percent_labels() {
  static const std::vector<const char*> labels = [] {
    std::vector<const char*> values;
    for (const auto& kv : ItemData::percent_names()) values.push_back(kv.second.c_str());
    return values;
  }();
  return labels;
}

const std::vector<EnumComboOptions>& field_enum_options() {
  static const std::vector<EnumComboOptions> options = [] {
    const auto& defs = UseItem::field_defs();
    std::vector<EnumComboOptions> list(defs.size());
    for (size_t i = 0; i < defs.size(); ++i) {
      if (defs[i].type == "enum") list[i].build(defs[i].enum_map, defs[i].enum_display_value);
    }
    return list;
  }();
  return options;
}

int type_field_index() {
  static const int index = [] {
    const auto& defs = UseItem::field_defs();
    for (size_t i = 0; i < defs.size(); ++i)
      if (defs[i].label == "类型") return static_cast<int>(i);
    return -1;
  }();
  return index;
}

bool render_item_identity_row(const char* label, const std::string* current_value, char* buffer,
                              size_t buffer_size, const char* input_id, bool& dirty) {
  ImGui::TableNextRow();
  ImGui::TableSetColumnIndex(0);
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(label);
  ImGui::TableSetColumnIndex(1);
  ImGui::AlignTextToFramePadding();
  if (current_value != nullptr) {
    ImGui::TextUnformatted(current_value->empty() ? "（空）" : current_value->c_str());
  } else {
    ImGui::TextDisabled("未读取");
  }
  ImGui::TableSetColumnIndex(2);
  ImGui::SetNextItemWidth(-FLT_MIN);
  if (ImGui::InputText(input_id, buffer, buffer_size)) {
    dirty = true;
  }
  return ImGui::IsItemDeactivatedAfterEdit();
}

void render_item_fields(App& app, UseNode& item) {
  AppSaveState& save = app.save_state();
  const auto& defs = UseItem::field_defs();
  const auto& options = field_enum_options();
  const SaveItemSnapshot* snapshot = save_item::current_item_snapshot(save);
  const auto find_field_index = [&](const char* label) {
    const auto found = std::find_if(defs.begin(), defs.end(),
                                    [label](const auto& field) { return field.label == label; });
    return static_cast<size_t>(found - defs.begin());
  };
  const size_t durability_index = find_field_index("耐久度");
  const size_t maximum_durability_index = find_field_index("耐久度上限");
  const bool pair_durability =
      durability_index < defs.size() && maximum_durability_index < defs.size();
  const int type_index = type_field_index();
  std::optional<int> type_value;
  if (type_index >= 0) {
    type_value = static_cast<int>(save.item_fields[static_cast<size_t>(type_index)]);
  }
  const auto current_value = [&](size_t field_index) -> std::string {
    if (snapshot == nullptr || field_index >= snapshot->fields.size() ||
        !snapshot->fields[field_index]) {
      return "未读取";
    }
    const int value = *snapshot->fields[field_index];
    const int enum_index =
        defs[field_index].type == "enum" ? options[field_index].index_of(value) : -1;
    return enum_index >= 0 ? options[field_index].labels[static_cast<size_t>(enum_index)]
                           : std::to_string(value);
  };
  const auto render_target = [&](size_t field_index, float width) {
    const auto& definition = defs[field_index];
    const bool forced = definition.force_when && definition.is_forced(type_value);
    const bool conditional_inactive =
        definition.conditional && definition.conditional->field == "类型" && type_value &&
        std::find(definition.conditional->values.begin(), definition.conditional->values.end(),
                  *type_value) == definition.conditional->values.end();
    ImGui::PushID(static_cast<int>(field_index));
    ImGui::SetNextItemWidth(width);
    ImGui::BeginDisabled(definition.readonly || forced || conditional_inactive);
    if (definition.type == "enum") {
      const EnumComboOptions& combo = options[field_index];
      const int shown =
          forced ? definition.force_when->value : static_cast<int>(save.item_fields[field_index]);
      int current = combo.index_of(shown);
      if (ImGui::Combo("##target", &current, EnumComboOptions::label_at,
                       const_cast<EnumComboOptions*>(&combo),
                       static_cast<int>(combo.labels.size())) &&
          current >= 0) {
        save_item::commit_item_field(save, item, field_index, definition,
                                     combo.values[static_cast<size_t>(current)]);
      }
    } else {
      int edit = static_cast<int>(save.item_fields[field_index]);
      if (forced) {
        edit = definition.force_when->value;
      } else if (conditional_inactive) {
        edit = -1;
      }
      if (ImGui::InputInt("##target", &edit, 1, 100)) {
        save_item::commit_item_field(save, item, field_index, definition, definition.clamp(edit));
      }
    }
    ImGui::EndDisabled();
    ImGui::PopID();
  };

  const float table_height = (std::max)(100.0f, ImGui::GetContentRegionAvail().y * 0.5f);
  const ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY |
                                ImGuiTableFlags_SizingStretchProp;
  if (!ImGui::BeginTable("saveitemfields", 3, flags, ImVec2(0.0f, table_height))) {
    return;
  }
  ImGui::TableSetupColumn("属性", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 13);
  ImGui::TableSetupColumn("当前属性值", ImGuiTableColumnFlags_WidthStretch, 1.0f);
  ImGui::TableSetupColumn("目标属性值", ImGuiTableColumnFlags_WidthStretch, 1.2f);
  ImGui::TableSetupScrollFreeze(0, 1);
  ImGui::TableHeadersRow();
  ImGui::PushID(std::to_string(save.item_edit_revision).c_str());
  const bool commit_name = render_item_identity_row(
      "道具名字", snapshot != nullptr ? &snapshot->name : nullptr, save.item_name_buf,
      sizeof(save.item_name_buf), "##saveitemname", save.item_name_dirty);
  const bool commit_alias = render_item_identity_row(
      "道具别名", snapshot != nullptr ? &snapshot->alias : nullptr, save.item_alias_buf,
      sizeof(save.item_alias_buf), "##saveitemalias", save.item_alias_dirty);
  for (size_t i = 0; i < defs.size(); ++i) {
    const BasicFieldCfg& def = defs[i];
    if (def.type == "string_ptr" || (pair_durability && i == maximum_durability_index)) {
      continue;
    }
    const bool paired = pair_durability && i == durability_index;

    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    std::string label = paired ? "耐久度（当前 / 上限）" : def.label;
    if (def.readonly) {
      label += "（只读）";
    }
    ImGui::TextUnformatted(label.c_str());
    if (def.hint && ImGui::IsItemHovered()) {
      ImGui::SetTooltip("%s", def.hint->c_str());
    } else if (paired && defs[maximum_durability_index].hint && ImGui::IsItemHovered()) {
      ImGui::SetTooltip("%s", defs[maximum_durability_index].hint->c_str());
    }
    ImGui::TableSetColumnIndex(1);
    ImGui::AlignTextToFramePadding();
    std::string displayed_value = current_value(i);
    if (paired) {
      displayed_value += " / " + current_value(maximum_durability_index);
    }
    ImGui::TextUnformatted(displayed_value.c_str());
    ImGui::TableSetColumnIndex(2);
    if (paired) {
      const float input_width = (ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize("/").x -
                                 ImGui::GetStyle().ItemSpacing.x * 2) *
                                0.5f;
      const float minimum_input_width =
          ImGui::CalcTextSize("000000").x + ImGui::GetStyle().FramePadding.x * 2 +
          (ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x) * 2;
      const bool inline_pair = input_width >= minimum_input_width;
      render_target(i, inline_pair ? input_width : -FLT_MIN);
      if (inline_pair) {
        ImGui::SameLine();
        ImGui::TextUnformatted("/");
        ImGui::SameLine();
      }
      render_target(maximum_durability_index, inline_pair ? input_width : -FLT_MIN);
    } else {
      render_target(i, -FLT_MIN);
    }
  }
  ImGui::PopID();
  ImGui::EndTable();
  // Identity commits rebuild the UI vectors, so defer them until all rows finish.
  if (commit_name) {
    save_item::commit_item_name(app, item);
  }
  if (commit_alias) {
    UseNode* selected_item = save_item::current_item_node(app);
    if (selected_item != nullptr) {
      save_item::commit_item_alias(app, *selected_item);
    }
  }
}

// 词条操作按钮行(应用到存档/从模板读取/另存为/添加/删除/清空), 放在两个属性表之间。
// 添加与清空只作用在本体; 宝石词条要逐条勾选后删除, 避免顺手清掉宝石节点。
void render_item_buttons(App& app, UseNode& item) {
  AppSaveState& save = app.save_state();

  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8, 4));
  // 写盘入口排第一个: 人物页的「应用人物数值」也在金钱行最显眼的位置。
  ImGui::BeginDisabled(!save.loaded);
  if (ImGui::Button("应用到use存档")) {
    save_on_apply(app);
    ImGui::EndDisabled();
    ImGui::PopStyleVar();
    return;  // Applying can replace the scene and invalidate item.
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button("从模板读取")) {
    std::string path =
        open_file_dialog(app_dir_w(), L"JSON 文件 (*.json)\0*.json\0所有文件 (*)\0*.*\0\0");
    if (!path.empty()) {
      save_item::load_item_template(app, item, path);
    }
  }
  ImGui::SameLine();
  if (ImGui::Button("另存为")) {
    std::string path = save_file_dialog(app_dir_w(), L"JSON 文件 (*.json)\0*.json\0\0");
    if (!path.empty()) {
      save_item::export_item_template(app, path);
    }
  }
  ImGui::SameLine();
  if (ImGui::Button("添加")) {
    save_item::add_body_affix(app, item);
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("在本体词条链末尾添加一条，不会写入镶嵌宝石。");
  }
  ImGui::SameLine();
  if (ImGui::Button("删除")) {
    save_item::delete_selected_affixes(app, item);
  }
  ImGui::SameLine();
  if (ImGui::Button("清空")) {
    save_item::clear_body_affixes(app, item);
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("只清空本体的词条节点，镶嵌宝石的词条保持不变。");
  }
  ImGui::PopStyleVar();
  ImGui::SameLine();
  size_t total_nodes = 0;
  for (const SaveAffixGroupView& group : save.item_affix_groups) total_nodes += group.nodes.size();
  ImGui::Text("属性数：%d", static_cast<int>(total_nodes));
}

// 非固定属性表: 本体节点在前, 每颗镶嵌宝石各占一行分组标题。
void render_affix_table(App& app, UseNode& item) {
  AppSaveState& save = app.save_state();
  const auto& groups = save.item_affix_groups;

  ImGui::Separator();
  ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                          ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY |
                          ImGuiTableFlags_NoHostExtendY;
  // 表格是页面最后一块, 高度直接吃满剩余空间: 窗口拉高/拉矮都跟着变。
  float table_height = ImGui::GetContentRegionAvail().y;
  if (table_height < 160.0f) table_height = 160.0f;
  if (!ImGui::BeginTable("saveitemattrs", 6, flags, ImVec2(0.0f, table_height))) return;
  ImGui::TableSetupColumn("选择", ImGuiTableColumnFlags_WidthFixed, 48.0f);
  ImGui::TableSetupColumn("属性名", ImGuiTableColumnFlags_WidthFixed, 220.0f);
  ImGui::TableSetupColumn("属性颜色", ImGuiTableColumnFlags_WidthFixed, 178.0f);
  ImGui::TableSetupColumn("类型", ImGuiTableColumnFlags_WidthFixed, 90.0f);
  ImGui::TableSetupColumn("当前属性值", ImGuiTableColumnFlags_WidthStretch, 1.0f);
  ImGui::TableSetupColumn("目标属性值", ImGuiTableColumnFlags_WidthStretch, 1.2f);
  ImGui::TableSetupScrollFreeze(0, 1);
  ImGui::TableHeadersRow();
  ImGui::PushID(std::to_string(save.item_edit_revision).c_str());

  for (size_t group_index = 0; group_index < groups.size(); ++group_index) {
    SaveAffixGroupView& group = save.item_affix_groups[group_index];
    ImGui::TableNextRow();
    if (ImGui::TableSetColumnIndex(0)) {
      ImGui::TextColored(ImVec4(0.65f, 0.85f, 1.0f, 1.0f), "%s", group.label.c_str());
    }
    UseNode* owner = save_item::affix_owner(item, group.gem_index);
    if (!owner) continue;
    for (size_t row = 0; row < group.nodes.size(); ++row) {
      UseAffixNode& node = group.nodes[row];
      ImGui::PushID(static_cast<int>(group_index * 1000 + row));
      ImGui::TableNextRow();
      if (ImGui::TableSetColumnIndex(0)) {
        bool selected = group.selected[row];
        if (ImGui::Checkbox("##sel", &selected)) group.selected[row] = selected;
      }
      bool changed = false;
      if (ImGui::TableSetColumnIndex(1)) {
        int current = -1;
        for (size_t k = 0; k < attr_ids().size(); ++k) {
          if (attr_ids()[k] == static_cast<uint32_t>(node.id)) {
            current = static_cast<int>(k);
            break;
          }
        }
        if (current < 0) {
          // 不在装备属性表里的 id(药品 0x124~0x127 等)按原始编号显示, 已知名字
          // 由 ItemData 补上, 免得 0x127 被截成 "27" 指到别的属性。
          const std::string display = ItemData::attr_display(static_cast<uint32_t>(node.id));
          ImGui::TextDisabled("%s", display.c_str());
        }
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::Combo("##name", &current, attr_labels().data(),
                         static_cast<int>(attr_labels().size()))) {
          if (current >= 0) {
            node.id = static_cast<int32_t>(attr_ids()[static_cast<size_t>(current)]);
            changed = true;
          }
        }
      }
      if (ImGui::TableSetColumnIndex(2)) {
        int current = AffixColor::index_of(node.color, node.active);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::Combo("##color", &current, AffixColor::labels(), AffixColor::label_count())) {
          AffixColor::value_of(current, &node.color, &node.active);
          changed = true;
        }
      }
      if (ImGui::TableSetColumnIndex(3)) {
        int current = node.a != 0.0f ? 1 : 0;
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::Combo("##percent", &current, percent_labels().data(),
                         static_cast<int>(percent_labels().size()))) {
          node.a = current == 1 ? 1.0f : 0.0f;
          changed = true;
        }
      }
      if (ImGui::TableSetColumnIndex(4)) {
        ImGui::AlignTextToFramePadding();
        if (row < group.current_values.size() && group.current_values[row]) {
          ImGui::Text("%.6g", static_cast<double>(*group.current_values[row]));
        } else {
          ImGui::TextDisabled("新增词条");
        }
      }
      if (ImGui::TableSetColumnIndex(5)) {
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::InputFloat("##value", &node.value, 1.0f, 100.0f, "%.6g")) {
          changed = true;
        }
      }
      if (changed) {
        save_item::patch_item_affix(save, *owner, row, node);
      }
      ImGui::PopID();
    }
  }
  ImGui::PopID();
  ImGui::EndTable();
}

}  // namespace

void render_save_item_tab(App& app) {
  AppSaveState& save = app.save_state();
  if (!save.loaded || !save.scene) {
    ImGui::TextDisabled("打开 .use 存档后显示道具。");
    return;
  }
  save_item::prepare_item_selection(app);

  // ---- 格位下拉 ----
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("物品:");
  ImGui::SameLine();
  const char* preview =
      save.item_slots.empty()
          ? "（该人物没有背包/快捷栏/装备物品）"
          : save.item_slots[static_cast<size_t>(save.item_slot_selected)].label.c_str();
  ImGui::SetNextItemWidth(520);
  ImGui::BeginDisabled(save.item_slots.empty());
  if (ImGui::BeginCombo("##saveitemslot", preview)) {
    for (int i = 0; i < static_cast<int>(save.item_slots.size()); ++i) {
      const std::string label =
          save.item_slots[static_cast<size_t>(i)].label + "##si" + std::to_string(i);
      if (ImGui::Selectable(label.c_str(), i == save.item_slot_selected)) {
        save_item::select_item_slot(app, i);
      }
    }
    ImGui::EndCombo();
  }
  ImGui::EndDisabled();

  // ---- 同格叠放实例 ----
  if (!save.item_slots.empty()) {
    const SaveItemSlotView& view = save.item_slots[static_cast<size_t>(save.item_slot_selected)];
    if (view.instances.size() > 1) {
      ImGui::SameLine();
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted("实例:");
      ImGui::SameLine();
      const std::string instance_preview = std::to_string(save.item_instance_selected + 1) + "/" +
                                           std::to_string(view.instances.size());
      ImGui::SetNextItemWidth(110);
      if (ImGui::BeginCombo("##saveiteminstance", instance_preview.c_str())) {
        for (int i = 0; i < static_cast<int>(view.instances.size()); ++i) {
          const std::string label = "实例 " + std::to_string(i + 1) + "/" +
                                    std::to_string(view.instances.size()) + "##ii" +
                                    std::to_string(i);
          if (ImGui::Selectable(label.c_str(), i == save.item_instance_selected))
            save_item::select_item_instance(app, i);
        }
        ImGui::EndCombo();
      }
    }
  }

  // 选择变化时重载当前物品。
  if (!save_item::refresh_selected_item(app)) {
    ImGui::TextDisabled("该人物没有可编辑的背包/快捷栏/装备物品。");
  }

  UseNode* item = save_item::current_item_node(app);
  if (item != nullptr && save.item_loaded) {
    ImGui::Separator();
    render_item_fields(app, *item);
    item = save_item::current_item_node(app);
  }

  // ---- 词条操作按钮行: 位于固定属性表与词条表之间 ----
  ImGui::Separator();
  if (item != nullptr && save.item_loaded) {
    render_item_buttons(app, *item);
  } else {
    // 没有可用物品时只留写盘入口, 免得这一页一个保存按钮都没有。
    ImGui::BeginDisabled(!save.loaded);
    if (ImGui::Button("应用到use存档")) {
      save_on_apply(app);
    }
    ImGui::EndDisabled();
  }

  if (!save.item_warnings.empty()) {
    ImGui::TextDisabled("格位异常 %d 条(已跳过, 不写盘)",
                        static_cast<int>(save.item_warnings.size()));
    if (ImGui::IsItemHovered()) {
      std::string text;
      for (size_t i = 0; i < save.item_warnings.size() && i < 12; ++i)
        text += save.item_warnings[i] + "\n";
      ImGui::SetTooltip("%s", text.c_str());
    }
  }
  if (!save.item_note.empty()) {
    ImGui::TextDisabled("%s", save.item_note.c_str());
  }
  ImGui::TextDisabled("当前属性值为上次主动读取的快照；编辑和保存不刷新，点击上方“读取属性”更新。");

  // Save/apply may have replaced the scene; selection is reloaded before reuse.
  save_item::refresh_selected_item(app);
  item = save_item::current_item_node(app);
  if (item == nullptr || !save.item_loaded) {
    return;
  }
  render_affix_table(app, *item);
}

}  // namespace poq
