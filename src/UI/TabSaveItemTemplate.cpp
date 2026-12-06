#include <exception>
#include <string>
#include <vector>

#include "Core/JsonTemplate.h"
#include "Core/UseItem.h"
#include "UI/App.h"
#include "UI/AppSaveState.h"
#include "UI/TabSaveItemDetail.h"

namespace poq::save_item {

void load_item_template(App& app, UseNode& item, const std::string& path) {
  AppSaveState& save = app.save_state();
  try {
    TemplateLoadResult result = JsonTemplate::load(path, UseItem::field_defs());
    for (size_t i = 0; i < UseItem::field_defs().size(); ++i) {
      const BasicFieldCfg& def = UseItem::field_defs()[i];
      if (def.type == "string_ptr") {
        continue;
      }
      const auto it = result.basic_values.find(def.label);
      if (it == result.basic_values.end()) {
        continue;
      }
      const int value = def.clamp(it->second);
      save.item_fields[i] = value;
      UseItem::write_field(item, def, value);
    }
    const auto name_it = result.basic_strings.find("道具名字");
    if (name_it != result.basic_strings.end() && !name_it->second.empty()) {
      UseItem::set_name(item, name_it->second);
    }
    const auto alias_it = result.basic_strings.find("道具别名");
    if (alias_it != result.basic_strings.end() && !alias_it->second.empty()) {
      UseItem::set_alias(item, alias_it->second);
    }
    std::vector<UseAffixNode> nodes;
    for (const ItemProperty& property : result.attrs) {
      UseAffixNode node;
      node.id = static_cast<int32_t>(property.attr_id);
      node.active = property.active;
      node.color = property.color;
      node.a = property.precent != 0 ? 1.0f : 0.0f;
      node.value = property.value;
      nodes.push_back(node);
    }
    int body_index = -1;
    for (size_t group_index = 0; group_index < save.item_affix_groups.size(); ++group_index) {
      SaveAffixGroupView& group = save.item_affix_groups[group_index];
      if (group.gem_index != -1) {
        continue;
      }
      body_index = static_cast<int>(group_index);
      group.nodes = nodes;
      group.selected.assign(group.nodes.size(), false);
      // Template rows replace the chain and have no surviving source-row identity.
      group.current_values.assign(group.nodes.size(), std::nullopt);
      break;
    }
    std::string write_error;
    if (body_index < 0) {
      save.item_note = "模板写入失败:本体词条链不可用。";
    } else if (write_affix_group(app, body_index, &write_error)) {
      remember_affix_provenance(save, body_index);
      save.item_note = "已从模板写入内存缓冲(未落盘)。";
      rebuild_item_slots(app, true);
      load_current_item(app);
    } else {
      save.item_note = "模板写入失败:" + write_error;
      load_current_item(app);
    }
  } catch (const std::exception& error) {
    save.item_note = std::string("模板加载失败:") + error.what();
  }
}

void export_item_template(App& app, const std::string& path) {
  AppSaveState& save = app.save_state();
  try {
    BasicState state;
    const auto& defs = UseItem::field_defs();
    for (size_t i = 0; i < defs.size(); ++i) {
      if (defs[i].type == "string_ptr") {
        continue;
      }
      state.ints[defs[i].label] = static_cast<int>(save.item_fields[i]);
    }
    state.strs["道具名字"] = save.item_name_buf;
    state.strs["道具别名"] = save.item_alias_buf;
    std::vector<ItemProperty> properties;
    for (const SaveAffixGroupView& group : save.item_affix_groups) {
      if (group.gem_index != -1) {
        continue;
      }
      for (const UseAffixNode& node : group.nodes) {
        properties.emplace_back(0, static_cast<uint32_t>(node.id), node.color, node.active,
                                node.a != 0.0f ? 1u : 0u, node.value);
      }
      break;
    }
    JsonTemplate::save(path, state, defs, properties);
    save.item_note = "已导出模板:" + path;
  } catch (const std::exception& error) {
    save.item_note = std::string("导出失败:") + error.what();
  }
}

}  // namespace poq::save_item
