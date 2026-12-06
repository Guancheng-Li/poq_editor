// Memory character tab: attribute, current value and editable replacement.

#include <algorithm>
#include <cfloat>
#include <string>
#include <vector>

#include "imgui.h"

#include "Core/Characters.h"
#include "UI/ApiChar.h"
#include "UI/App.h"
#include "UI/AppCharState.h"
#include "UI/NumericInput.h"

namespace poq {

namespace {

std::string format_current_value(const CharFieldCfg& field, const CharValue& value) {
  if (field.kind == CharKind::StringPtr) {
    return value.str.empty() ? "（空）" : value.str;
  }
  if (field.kind == CharKind::Pair) {
    return std::to_string(value.lo) + " / " + std::to_string(value.hi);
  }
  if (field.kind == CharKind::Enum) {
    const auto label = field.enum_map.find(value.lo);
    if (label != field.enum_map.end()) {
      return label->second + "（" + std::to_string(value.lo) + "）";
    }
  }
  return std::to_string(value.lo);
}

void render_character_editor(CharWidget& widget, const CharFieldCfg& field,
                             EnumComboOptions& enum_options) {
  ImGui::SetNextItemWidth(-FLT_MIN);
  if (field.kind == CharKind::StringPtr) {
    ImGui::InputText("##value", widget.strbuf, sizeof(widget.strbuf));
  } else if (field.kind == CharKind::Enum) {
    int selected = enum_options.index_of(widget.intval);
    if (ImGui::Combo("##value", &selected, EnumComboOptions::label_at, &enum_options,
                     static_cast<int>(enum_options.labels.size())) &&
        selected >= 0) {
      widget.intval = enum_options.values[static_cast<size_t>(selected)];
    }
  } else if (field.kind == CharKind::Pair) {
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const float separator_width = ImGui::CalcTextSize("/").x;
    const float input_width =
        (ImGui::GetContentRegionAvail().x - separator_width - spacing * 2) * 0.5f;
    const float minimum_input_width =
        ImGui::CalcTextSize("000000").x + ImGui::GetStyle().FramePadding.x * 2 +
        (ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x) * 2;
    const bool inline_pair = input_width >= minimum_input_width;
    ImGui::SetNextItemWidth(inline_pair ? input_width : -FLT_MIN);
    ImGui::InputInt("##lower", &widget.pair_lo, 1, 100);
    if (inline_pair) {
      ImGui::SameLine();
      ImGui::TextUnformatted("/");
      ImGui::SameLine();
    }
    ImGui::SetNextItemWidth(inline_pair ? input_width : -FLT_MIN);
    ImGui::InputInt("##upper", &widget.pair_hi, 1, 100);
  } else {
    ImGui::InputInt("##value", &widget.intval, 1, 100);
  }
}

void render_money_row(AppCharState& state) {
  ImGui::TableNextRow();
  ImGui::TableNextColumn();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("金钱（扶苏）");
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("使用上方“修改金钱”单独保存，不随当前选择的角色改变。");
  }
  ImGui::TableNextColumn();
  ImGui::AlignTextToFramePadding();
  if (state.money_loaded) {
    ImGui::Text("%d", state.money_current_value);
  } else {
    ImGui::TextDisabled("未读取");
  }
  ImGui::TableNextColumn();
  if (state.money_loaded) {
    ImGui::SetNextItemWidth(-FLT_MIN);
    input_integer_text("##money", state.money_buf, sizeof(state.money_buf), 0, 99999999,
                       state.money_current_value);
  } else {
    ImGui::TextDisabled("未读取");
  }
}

void render_character_row(App& app, size_t field_index, EnumComboOptions& enum_options) {
  auto& state = app.char_state();
  const auto& field = char_fields()[field_index];
  const auto current = state.current_values.find(field.label);
  const bool loaded = field_index < state.char_widgets.size() &&
                      state.char_widgets[field_index].loaded &&
                      current != state.current_values.end();
  ImGui::PushID(static_cast<int>(field_index));
  ImGui::TableNextRow();
  ImGui::TableNextColumn();
  ImGui::AlignTextToFramePadding();
  std::string label = field.label;
  if (field.label == "姓名" || field.label == "别名" || field.label == "职业" ||
      field.label == "性别") {
    label += "（谨慎修改）";
  }
  if (field.kind == CharKind::Pair) {
    label += field.label == "生命" || field.label == "精气" ? "（当前 / 上限）"
             : field.label == "经验"                        ? "（当前 / 升级）"
                                                            : "（下限 / 上限）";
  }
  ImGui::TextUnformatted(label.c_str());
  if (field.hint && ImGui::IsItemHovered()) {
    ImGui::SetTooltip("%s", field.hint->c_str());
  }
  ImGui::TableNextColumn();
  ImGui::AlignTextToFramePadding();
  if (loaded) {
    const auto text = format_current_value(field, current->second);
    ImGui::TextUnformatted(text.c_str());
  } else {
    ImGui::TextDisabled(state.char_addrs.empty() ? "未读取" : "读取失败");
  }
  ImGui::TableNextColumn();
  if (!loaded) {
    ImGui::TextDisabled("未读取");
  } else if (!field.writable) {
    ImGui::TextDisabled("只读");
  } else {
    const bool locked = !is_char_field_editable(app, field);
    ImGui::BeginDisabled(locked);
    render_character_editor(state.char_widgets[field_index], field, enum_options);
    ImGui::EndDisabled();
    if (locked && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("该属性由模式锁定或正在等待恢复原值。");
    }
  }
  ImGui::PopID();
}

}  // namespace

void render_char_tab(App& app) {
  auto& state = app.char_state();
  ImGui::TextUnformatted("角色:");
  ImGui::SameLine();
  const auto& member_labels = state.char_labels;
  const bool selection_valid =
      state.char_selected >= 0 && static_cast<size_t>(state.char_selected) < member_labels.size();
  const char* preview = selection_valid
                            ? member_labels[static_cast<size_t>(state.char_selected)].c_str()
                            : "（未读取）";
  ImGui::SetNextItemWidth(320);
  ImGui::BeginDisabled(member_labels.empty());
  if (ImGui::BeginCombo("##char", preview)) {
    for (size_t member_index = 0; member_index < member_labels.size(); ++member_index) {
      ImGui::PushID(static_cast<int>(member_index));
      const bool selected = state.char_selected == static_cast<int>(member_index);
      if (ImGui::Selectable(member_labels[member_index].c_str(), selected) && !selected) {
        state.char_selected = static_cast<int>(member_index);
        rebuild_char_widgets(app);
      }
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button("读取属性")) {
    on_char_read(app);
  }
  ImGui::SameLine();
  ImGui::BeginDisabled(!selection_valid || state.current_values.empty());
  if (ImGui::Button("保存属性")) {
    on_char_save(app);
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  bool filter_on = state.char_filter;
  if (ImGui::Checkbox("角色属性校验过滤", &filter_on)) {
    if (!filter_on) {
      state.char_filter_warn = true;
    }
    state.char_filter = filter_on;
  }

  ImGui::BeginDisabled(!state.money_loaded);
  if (ImGui::Button("修改金钱")) {
    on_money_apply(app);
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  bool invincible = state.ck_invincible;
  if (ImGui::Checkbox("无敌模式", &invincible)) {
    state.ck_invincible = invincible;
    on_invincible_toggled(app, invincible);
  }
  ImGui::SameLine();
  bool instant_kill = state.ck_kill;
  if (ImGui::Checkbox("一击必杀", &instant_kill)) {
    state.ck_kill = instant_kill;
    on_kill_toggled(app, instant_kill);
  }
  if (!state.char_status.empty()) {
    ImGui::TextWrapped("%s", state.char_status.c_str());
  }
  if (!app.hidden && !state.char_slot_probe.empty() && ImGui::CollapsingHeader("槽位探测")) {
    for (size_t slot_index = 0; slot_index < state.char_slot_probe.size(); ++slot_index) {
      ImGui::TextDisabled("槽%zu=%s", slot_index + 1, state.char_slot_probe[slot_index].c_str());
    }
  }
  // 关闭"角色属性校验过滤"时的警告弹窗(居中、不可移动)
  if (state.char_filter_warn) {
    state.char_filter_warn = false;
    ImGui::OpenPopup("警告##charfilter");
  }
  ImGui::SetNextWindowSize(ImVec2(460, 170), ImGuiCond_Appearing);
  if (ImGui::BeginPopupModal(
          "警告##charfilter", nullptr,
          ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse)) {
    // 每帧强制整窗居中(不依赖 Appearing 锚点,避免 AutoResize 导致偏位)
    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetWindowPos(ImVec2(center.x - ImGui::GetWindowSize().x * 0.5f,
                               center.y - ImGui::GetWindowSize().y * 0.5f));
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 20);
    ImGui::TextWrapped("如果取消校验过滤，可能识别出其他角色，请谨慎修改！");
    ImGui::Spacing();
    const float button_width = 120;
    ImGui::SetCursorPosX((ImGui::GetWindowSize().x - button_width) * 0.5f);
    ImGui::SetCursorPosY(ImGui::GetWindowSize().y - 40);
    if (ImGui::Button("确认", ImVec2(button_width, 0))) {
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }

  ImGui::Separator();

  static std::vector<EnumComboOptions> field_options = [] {
    const auto& fields = char_fields();
    std::vector<EnumComboOptions> options(fields.size());
    for (size_t field_index = 0; field_index < fields.size(); ++field_index) {
      if (fields[field_index].kind == CharKind::Enum) {
        options[field_index].build(fields[field_index].enum_map, true);
      }
    }
    return options;
  }();

  const float footer_height =
      ImGui::GetTextLineHeightWithSpacing() * 3 + ImGui::GetStyle().ItemSpacing.y * 2;
  const float table_height =
      (std::max)(ImGui::GetFrameHeight() * 4, ImGui::GetContentRegionAvail().y - footer_height);
  const ImGuiTableFlags table_flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                      ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable |
                                      ImGuiTableFlags_SizingStretchProp;
  if (ImGui::BeginTable("character_attributes", 3, table_flags, ImVec2(-FLT_MIN, table_height))) {
    ImGui::TableSetupColumn("属性", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 13);
    ImGui::TableSetupColumn("当前属性值", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableSetupColumn("目标属性值", ImGuiTableColumnFlags_WidthStretch, 1.2f);
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableHeadersRow();
    ImGui::PushID(state.active_widget_member.c_str());
    ImGui::PushID(std::to_string(state.read_generation).c_str());
    render_money_row(state);
    for (size_t field_index = 0; field_index < char_fields().size(); ++field_index) {
      const auto& label = char_fields()[field_index].label;
      if (label == "剩余属性点" || label == "剩余技能点") {
        continue;
      }
      render_character_row(app, field_index, field_options[field_index]);
      if (label == "智慧") {
        for (const char* points_label : {"剩余属性点", "剩余技能点"}) {
          const int points_index = find_char_field(points_label);
          if (points_index >= 0) {
            const auto points_field = static_cast<size_t>(points_index);
            render_character_row(app, points_field, field_options[points_field]);
          }
        }
      }
    }
    ImGui::PopID();
    ImGui::PopID();
    ImGui::EndTable();
  }
  ImGui::TextDisabled(
      "当前属性值为最近一次读取的快照，保存不刷新；点击“读取属性”查看写入结果。金钱单独保存。");
  ImGui::TextDisabled("姓名、别名新文本不得超过当前字符串的 GBK 字节数，且最多 50 个 UTF-8 字节。");
  ImGui::TextDisabled("移动速度、视野修改后需切换场景或读档生效。");
}
}  // namespace poq
