#pragma once
// 人物 tab 专用状态(从 App 拆出): 含 CharValue / 锁原值缓存等。
// 仅 CharTab*、CharacterTabLogic、App.cpp 等需要访问处 include; App.h 不拉 Characters.h。

#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "Core/Characters.h"
#include "UI/AppCommon.h"

namespace poq {

struct AppCharState {
  std::map<std::string, uintptr_t> char_addrs;
  std::map<std::string, CharacterTarget> character_targets;
  uint64_t character_session = 0;
  std::string character_module;
  std::vector<std::string> char_names;
  // Stable display snapshots, parallel to char_names (which contains internal keys).
  std::vector<std::string> char_labels;
  // Latest aliases from memory, parallel to the stable keys; labels are separate snapshots.
  std::vector<std::string> char_aliases;
  int char_selected = 0;
  std::vector<CharWidget> char_widgets;
  std::map<std::string, CharValue> current_values;
  uint64_t read_generation = 0;
  std::map<std::string, std::map<std::string, CharValue>> read_values;
  std::map<std::string, std::vector<CharWidget>> member_widgets;
  std::string active_widget_member;
  char money_buf[32] = {0};
  int money_current_value = 0;
  bool money_loaded = false;
  bool ck_invincible = false;
  bool ck_kill = false;
  std::map<std::string, std::map<std::string, CharValue>> def_cache;
  std::map<std::string, std::map<std::string, CharValue>> hit_cache;
  float lock_accum = 0.0f;
  std::string char_status;
  std::vector<std::string> char_slot_probe;
  bool char_filter = true;
  bool char_filter_warn = false;

  static bool target_differs_from_snapshot(const CharWidget& widget, const CharFieldCfg& field,
                                           const CharValue& snapshot) {
    if (field.kind == CharKind::StringPtr) {
      return widget.strbuf != snapshot.str;
    }
    if (field.kind == CharKind::Pair) {
      return widget.pair_lo != snapshot.lo || widget.pair_hi != snapshot.hi;
    }
    return widget.intval != snapshot.lo;
  }

  static void assign_target_widget(CharWidget& widget, const CharFieldCfg& field,
                                   const CharValue& value) {
    if (field.kind == CharKind::StringPtr) {
      std::snprintf(widget.strbuf, sizeof(widget.strbuf), "%s", value.str.c_str());
    } else if (field.kind == CharKind::Pair) {
      widget.pair_lo = value.lo;
      widget.pair_hi = value.hi;
    } else {
      widget.intval = value.lo;
    }
    widget.loaded = true;
  }

  void cache_active_targets() {
    if (!active_widget_member.empty()) {
      member_widgets[active_widget_member] = char_widgets;
    }
  }

  // Selection only exchanges cached forms; it never reads the process.
  void load_selected_targets() {
    cache_active_targets();
    active_widget_member.clear();
    char_widgets.clear();
    current_values.clear();
    if (char_selected < 0 || static_cast<size_t>(char_selected) >= char_names.size()) {
      return;
    }
    const auto& member = char_names[static_cast<size_t>(char_selected)];
    const auto snapshot = read_values.find(member);
    const auto draft = member_widgets.find(member);
    if (snapshot == read_values.end() || draft == member_widgets.end()) {
      return;
    }
    active_widget_member = member;
    current_values = snapshot->second;
    char_widgets = draft->second;
  }

  // A successful explicit Read starts a new baseline and new target forms.
  void replace_read_snapshots(std::map<std::string, std::map<std::string, CharValue>> snapshots) {
    ++read_generation;
    read_values = std::move(snapshots);
    member_widgets.clear();
    active_widget_member.clear();
    for (const auto& member : read_values) {
      auto& widgets = member_widgets[member.first];
      widgets.resize(char_fields().size());
      for (size_t field_index = 0; field_index < char_fields().size(); ++field_index) {
        const auto& field = char_fields()[field_index];
        const auto value = member.second.find(field.label);
        if (value != member.second.end()) {
          assign_target_widget(widgets[field_index], field, value->second);
        }
      }
    }
    load_selected_targets();
  }

  void update_target_value(const std::string& member, const std::string& label,
                           const CharValue& value) {
    cache_active_targets();
    const auto draft = member_widgets.find(member);
    if (draft == member_widgets.end()) {
      return;
    }
    for (size_t field_index = 0; field_index < char_fields().size(); ++field_index) {
      const auto& field = char_fields()[field_index];
      if (field.label == label && field_index < draft->second.size()) {
        assign_target_widget(draft->second[field_index], field, value);
        if (active_widget_member == member) {
          char_widgets[field_index] = draft->second[field_index];
        }
        return;
      }
    }
  }

  void restore_character_selection(const std::string& previous_key) {
    char_selected = 0;
    for (size_t member_index = 0; member_index < char_names.size(); ++member_index) {
      if (char_names[member_index] == previous_key) {
        char_selected = static_cast<int>(member_index);
        break;
      }
    }
  }

  void clear_memory_targets() {
    ++character_session;
    char_addrs.clear();
    character_targets.clear();
    character_module.clear();
    char_names.clear();
    char_labels.clear();
    char_aliases.clear();
    char_widgets.clear();
    current_values.clear();
    read_values.clear();
    member_widgets.clear();
    active_widget_member.clear();
    char_slot_probe.clear();
    char_selected = 0;
    money_buf[0] = '\0';
    money_current_value = 0;
    money_loaded = false;
    ck_invincible = false;
    ck_kill = false;
    def_cache.clear();
    hit_cache.clear();
    lock_accum = 0.0f;
  }
};

}  // namespace poq
