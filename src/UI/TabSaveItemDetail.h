#pragma once

#include <cstddef>
#include <string>

#include "Core/UseItem.h"

namespace poq {

struct App;
struct AppSaveState;
struct SaveItemSnapshot;

namespace save_item {

void prepare_item_selection(App& app);
void select_item_slot(App& app, int slot_index);
void select_item_instance(App& app, int instance_index);
// Returns whether an entry is selected, even if loading its node fails.
bool refresh_selected_item(App& app);
UseNode* current_item_node(App& app);
void rebuild_item_slots(App& app, bool keep_selection);
void load_current_item(App& app);
const SaveItemSnapshot* current_item_snapshot(const AppSaveState& save);
void remember_affix_provenance(AppSaveState& save, int group_index);
std::string flush_item_identity(App& app);

void commit_item_name(App& app, UseNode& item);
void commit_item_alias(App& app, UseNode& item);
void commit_item_field(AppSaveState& save, UseNode& item, std::size_t field_index,
                       const BasicFieldCfg& def, int value);

UseNode* affix_owner(UseNode& item, int gem_index);
bool write_affix_group(App& app, int group_index, std::string* error);
void add_body_affix(App& app, UseNode& item);
void delete_selected_affixes(App& app, UseNode& item);
void clear_body_affixes(App& app, UseNode& item);
void patch_item_affix(AppSaveState& save, UseNode& owner, std::size_t row,
                      const UseAffixNode& node);

void load_item_template(App& app, UseNode& item, const std::string& path);
void export_item_template(App& app, const std::string& path);

}  // namespace save_item
}  // namespace poq
