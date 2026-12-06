// 道具 Tab —— 固定属性对照表 + 词条表格 UI (MainWindow 道具页调用)。

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "imgui.h"

#include "Core/GameModder.h"
#include "Core/ItemData.h"
#include "Core/ItemProperty.h"
#include "UI/ApiChar.h"
#include "UI/App.h"
#include "UI/AppCfgState.h"
#include "UI/AppItemState.h"
#include "UI/UiAffixColor.h"

namespace poq {

int index_of(const std::vector<uint32_t>& ids, uint32_t v) {
  for (size_t i = 0; i < ids.size(); ++i)
    if (ids[i] == v) return static_cast<int>(i);
  return -1;
}

void render_basic_fields(App& app) {
  const auto type_value = app.current_type_value();
  const auto& fields = app.cfg().basic_fields;
  const auto find_field_index = [&](const char* label) {
    const auto found = std::find_if(fields.begin(), fields.end(),
                                    [label](const auto& field) { return field.label == label; });
    return static_cast<size_t>(found - fields.begin());
  };
  const size_t durability_index = find_field_index("耐久度");
  const size_t maximum_durability_index = find_field_index("耐久度上限");
  const bool pair_durability =
      durability_index < fields.size() && maximum_durability_index < fields.size();

  const auto current_value = [&](size_t field_index) -> std::string {
    if (!app.item().has_current_snapshot) {
      return "未读取";
    }
    const auto& field = fields[field_index];
    if (field.type == "string_ptr") {
      const auto current = app.item().current_basic.strs.find(field.label);
      if (current == app.item().current_basic.strs.end()) {
        return "读取失败";
      }
      return current->second.empty() ? "（空）" : current->second;
    }
    const auto current = app.item().current_basic.ints.find(field.label);
    return current != app.item().current_basic.ints.end()
               ? field_value_display(app, field.label.c_str(), current->second)
               : "读取失败";
  };
  const auto render_target = [&](size_t field_index, float width) {
    const auto& field = fields[field_index];
    auto& widget = app.item().basic[field_index];
    const bool forced = field.force_when && field.is_forced(type_value);
    const bool conditional_inactive =
        field.conditional && field.conditional->field == "类型" &&
        !(type_value &&
          std::find(field.conditional->values.begin(), field.conditional->values.end(),
                    *type_value) != field.conditional->values.end());
    ImGui::PushID(static_cast<int>(field_index));
    ImGui::SetNextItemWidth(width);
    ImGui::BeginDisabled(field.readonly || forced || conditional_inactive);
    if (field.type == "string_ptr") {
      ImGui::InputText("##new", widget.strbuf, sizeof(widget.strbuf));
    } else if (widget.is_enum) {
      auto& options = app.item().basic_enum_options[field_index];
      const int displayed_value = forced ? field.force_when->value : widget.enum_val;
      int selected_index = options.index_of(displayed_value);
      if (ImGui::Combo("##new", &selected_index, EnumComboOptions::label_at, &options,
                       static_cast<int>(options.labels.size())) &&
          selected_index >= 0) {
        widget.enum_val = options.values[static_cast<size_t>(selected_index)];
      }
    } else {
      int edited_value = widget.intval;
      if (forced) {
        edited_value = field.force_when->value;
      } else if (conditional_inactive) {
        edited_value = -1;
      }
      if (ImGui::InputInt("##new", &edited_value, 1, 100)) {
        widget.intval = edited_value;
      }
    }
    ImGui::EndDisabled();
    ImGui::PopID();
  };

  const float available_height = ImGui::GetContentRegionAvail().y;
  const float desired_height =
      ImGui::GetFrameHeightWithSpacing() * static_cast<float>(fields.size() + 1);
  const float table_height = (std::min)(desired_height, (std::max)(1.0f, available_height * 0.5f));
  const ImGuiTableFlags table_flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                      ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable |
                                      ImGuiTableFlags_SizingStretchProp;
  if (ImGui::BeginTable("item_basic_fields", 3, table_flags, ImVec2(-FLT_MIN, table_height))) {
    ImGui::TableSetupColumn("属性", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 13);
    ImGui::TableSetupColumn("当前属性值", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableSetupColumn("目标属性值", ImGuiTableColumnFlags_WidthStretch, 1.2f);
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableHeadersRow();
    ImGui::PushID(std::to_string(app.item().edit_revision).c_str());
    for (size_t field_index = 0; field_index < fields.size(); ++field_index) {
      if (pair_durability && field_index == maximum_durability_index) {
        continue;
      }
      const auto& field = fields[field_index];
      const bool paired = pair_durability && field_index == durability_index;
      ImGui::PushID(static_cast<int>(field_index));
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(0);
      const std::string label =
          paired ? "耐久度（当前 / 上限）" : field.label + (field.readonly ? "（只读）" : "");
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted(label.c_str());
      if (field.hint && ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", field.hint->c_str());
      } else if (paired && fields[maximum_durability_index].hint && ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", fields[maximum_durability_index].hint->c_str());
      }

      ImGui::TableSetColumnIndex(1);
      ImGui::AlignTextToFramePadding();
      std::string displayed_value = current_value(field_index);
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
        render_target(field_index, inline_pair ? input_width : -FLT_MIN);
        if (inline_pair) {
          ImGui::SameLine();
          ImGui::TextUnformatted("/");
          ImGui::SameLine();
        }
        render_target(maximum_durability_index, inline_pair ? input_width : -FLT_MIN);
      } else {
        render_target(field_index, -FLT_MIN);
      }
      ImGui::PopID();
    }
    ImGui::PopID();
    ImGui::EndTable();
  }
}

// 词条操作按钮行: 由道具页放在固定属性表与词条表之间。
void render_attr_buttons(App& app) {
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8, 4));
  if (ImGui::Button("读取属性")) on_read(app);
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip(
        "初始化后, 先在游戏中拿起物品并保持在光标上, 再切出点击读取。\n"
        "读取不清空已捕获的物品, 不需要倒计时或再次拿起。");
  }
  ImGui::SameLine();
  if (ImGui::Button("从模板读取")) on_load_tpl(app);
  ImGui::SameLine();
  ImGui::BeginDisabled(!app.item().loaded_target);
  if (ImGui::Button("保存属性")) on_save(app);
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button("另存为")) on_save_as(app);
  ImGui::SameLine();
  if (ImGui::Button("添加")) {
    ++app.item().edit_revision;
    app.item().attr_source_indices.resize(app.item().attrs.size());
    app.item().attrs.push_back(ItemProperty());
    app.item().attr_sel.push_back(false);
    app.item().attr_source_indices.push_back(std::nullopt);
  }
  ImGui::SameLine();
  if (ImGui::Button("删除")) {
    app.item().attr_source_indices.resize(app.item().attrs.size());
    for (int r = static_cast<int>(app.item().attrs.size()) - 1; r >= 0; --r) {
      if (r < static_cast<int>(app.item().attr_sel.size()) &&
          app.item().attr_sel[static_cast<size_t>(r)]) {
        app.item().attrs.erase(app.item().attrs.begin() + r);
        ++app.item().edit_revision;
        app.item().attr_sel.erase(app.item().attr_sel.begin() + r);
        app.item().attr_source_indices.erase(app.item().attr_source_indices.begin() + r);
      }
    }
  }
  ImGui::SameLine();
  if (ImGui::Button("清空")) {
    ++app.item().edit_revision;
    app.item().attrs.clear();
    app.item().attr_sel.clear();
    app.item().attr_source_indices.clear();
  }
  ImGui::SameLine();
  if (ImGui::Button("重置节点池")) {
    if (!app.modder().mem().is_open()) {
      app.set_status("请先点击\"初始化\"。");
    } else if (app.modder().reset_pool()) {
      app.set_status("已启用空闲节点池, 已写入物品的词条保留。");
    } else {
      app.set_status("重置节点池失败(池不存在或清零失败)。");
    }
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip(
        "为新增词条启用空闲节点池。\n"
        "已被物品引用的旧节点保留, 不会清零或被其他物品复用。\n"
        "旧池内存随游戏进程退出释放。");
  }
  ImGui::SameLine();
  if (ImGui::Button("复制上一件物品")) on_copy_prev_item(app);
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip(
        "把上次读取/保存的那件物品的词条,复制到当前物品上。\n"
        "不复制基础属性(名字、耐久等各物品独立)。\n"
        "用法:读取并改好一把武器后,捡起新武器,直接点此按钮。");
  }
  ImGui::PopStyleVar();
  ImGui::SameLine();
  ImGui::Text("属性数：%d", static_cast<int>(app.item().attrs.size()));
  ImGui::TextDisabled("当前属性值保留读取快照,保存只刷新目标值;再次读取可更新快照。");
  ImGui::TextDisabled("新增、模板或复制词条在再次读取前显示为新增词条;内存写入后仍待游戏刷新。");
}

void render_attr_table(App& app, float height) {
  static const std::vector<std::string>& name_items = ItemData::attr_display_list_ref();
  static std::vector<const char*> name_items_c;
  if (name_items_c.empty())
    for (const auto& s : name_items) name_items_c.push_back(s.c_str());
  static const std::vector<const char*> percent_items_c = [] {
    const auto& names = ItemData::percent_names();
    std::vector<const char*> labels;
    labels.reserve(names.size());
    for (const auto& entry : names) {
      labels.push_back(entry.second.c_str());
    }
    return labels;
  }();
  // 属性颜色下拉: 颜色字段 + node_flag@0x10(隐藏/激活) 合成 6 项,
  // 文案与转换集中在 UiAffixColor, 与 GAM/USE 道具页同源。

  ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                          ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY |
                          ImGuiTableFlags_NoHostExtendY;
  if (ImGui::BeginTable("attrs", 6, flags, ImVec2(0.0f, height))) {
    ImGui::TableSetupColumn("选择", ImGuiTableColumnFlags_WidthFixed, 48.0f);
    ImGui::TableSetupColumn("属性名", ImGuiTableColumnFlags_WidthFixed, 220.0f);
    ImGui::TableSetupColumn("属性颜色", ImGuiTableColumnFlags_WidthFixed, 178.0f);
    ImGui::TableSetupColumn("类型", ImGuiTableColumnFlags_WidthFixed, 90.0f);
    ImGui::TableSetupColumn("当前属性值", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableSetupColumn("目标属性值", ImGuiTableColumnFlags_WidthStretch, 1.2f);
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableHeadersRow();
    ImGui::PushID(std::to_string(app.item().edit_revision).c_str());

    for (int r = 0; r < static_cast<int>(app.item().attrs.size()); ++r) {
      ItemProperty& p = app.item().attrs[static_cast<size_t>(r)];
      ImGui::PushID(r);
      ImGui::TableNextRow();
      if (ImGui::TableSetColumnIndex(0)) {
        ImGui::SetNextItemWidth(-FLT_MIN);
        bool sel = app.item().attr_sel[static_cast<size_t>(r)];
        if (ImGui::Checkbox("##sel", &sel)) app.item().attr_sel[static_cast<size_t>(r)] = sel;
      }
      if (ImGui::TableSetColumnIndex(1)) {
        int cur = index_of(app.item().attr_ids, p.attr_id);
        if (cur < 0) {
          // 药品等词条 id 不在装备属性表里: 直接显示编号(和已知名字), 不让下拉框空着。
          const std::string display = ItemData::attr_display(static_cast<uint32_t>(p.attr_id));
          ImGui::TextDisabled("%s", display.c_str());
        }
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::Combo("##name", &cur, name_items_c.data(),
                         static_cast<int>(name_items_c.size()))) {
          if (cur >= 0) p.attr_id = app.item().attr_ids[static_cast<size_t>(cur)];
        }
      }
      if (ImGui::TableSetColumnIndex(2)) {
        int cur = AffixColor::index_of(p.color, p.active);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::Combo("##color", &cur, AffixColor::labels(), AffixColor::label_count())) {
          AffixColor::value_of(cur, &p.color, &p.active);
        }
      }
      if (ImGui::TableSetColumnIndex(3)) {
        int cur = index_of(app.item().percent_ids, p.precent);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::Combo("##prec", &cur, percent_items_c.data(),
                         static_cast<int>(percent_items_c.size()))) {
          if (cur >= 0) p.precent = app.item().percent_ids[static_cast<size_t>(cur)];
        }
      }
      if (ImGui::TableSetColumnIndex(4)) {
        const size_t row_index = static_cast<size_t>(r);
        const auto source_index = row_index < app.item().attr_source_indices.size()
                                      ? app.item().attr_source_indices[row_index]
                                      : std::nullopt;
        ImGui::AlignTextToFramePadding();
        if (app.item().has_current_snapshot && source_index &&
            *source_index < app.item().current_attrs.size()) {
          ImGui::Text("%.6g", app.item().current_attrs[*source_index].value);
        } else {
          ImGui::TextDisabled("新增词条");
        }
      }
      if (ImGui::TableSetColumnIndex(5)) {
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputFloat("##val", &p.value, 1.0f, 100.0f, "%.6g");
      }
      ImGui::PopID();
    }
    ImGui::PopID();
    ImGui::EndTable();
  }
}
}  // namespace poq
