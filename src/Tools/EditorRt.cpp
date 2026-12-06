#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "imgui.h"

#include "Core/UseFile.h"
#include "Core/UseItem.h"
#include "UI/ApiChar.h"
#include "UI/ApiSave.h"
#include "UI/App.h"
#include "UI/AppGamState.h"
#include "UI/AppItemState.h"
#include "UI/AppSaveState.h"
#include "UI/TabSaveItemDetail.h"

namespace {

void require(bool passed, const char* description) {
  if (!passed) {
    throw std::runtime_error(description);
  }
  std::printf("[PASS] %s\n", description);
}

class TemporaryFile {
public:
  TemporaryFile() {
    char directory[MAX_PATH] = {};
    char filename[MAX_PATH] = {};
    if (::GetTempPathA(MAX_PATH, directory) == 0 ||
        ::GetTempFileNameA(directory, "ert", 0, filename) == 0) {
      throw std::runtime_error("Cannot create temporary regression file");
    }
    path = filename;
  }

  ~TemporaryFile() { ::DeleteFileA(path.c_str()); }
  TemporaryFile(const TemporaryFile&) = delete;
  TemporaryFile& operator=(const TemporaryFile&) = delete;

  std::string path;
};

std::vector<uint8_t> serialize(const poq::UseScene& scene) {
  std::vector<uint8_t> bytes;
  std::string error;
  if (!poq::UseFile::serialize(scene, &bytes, error)) {
    throw std::runtime_error(error);
  }
  return bytes;
}

poq::UseScene load_scene(const std::string& path) {
  poq::UseScene scene;
  std::string error;
  if (!poq::UseFile::load(path, scene, error)) {
    throw std::runtime_error(error);
  }
  return scene;
}

size_t field_index(const char* key) {
  const auto& fields = poq::UseFile::field_defs();
  for (size_t index = 0; index < fields.size(); ++index) {
    if (std::strcmp(fields[index].key, key) == 0) {
      return index;
    }
  }
  throw std::runtime_error("Missing character regression field");
}

size_t select_item_with_affixes(poq::App& app) {
  auto& save = app.save_state();
  for (size_t slot_index = 0; slot_index < save.item_slots.size(); ++slot_index) {
    for (size_t instance_index = 0; instance_index < save.item_slots[slot_index].instances.size();
         ++instance_index) {
      const auto entry = save.item_slots[slot_index].instances[instance_index];
      auto path = save.scene->members[static_cast<size_t>(entry.member_index)].path;
      path.push_back(entry.child_index);
      const auto* item = poq::UseFile::node_at(*save.scene, path);
      std::vector<poq::UseAffixNode> nodes;
      std::string error;
      if (item == nullptr || !poq::UseItem::read_affixes(*item, &nodes, error) ||
          nodes.size() < 2) {
        continue;
      }
      poq::save_item::select_item_slot(app, static_cast<int>(slot_index));
      poq::save_item::select_item_instance(app, static_cast<int>(instance_index));
      if (!poq::save_item::refresh_selected_item(app) || !save.item_loaded) {
        throw std::runtime_error("Cannot load selected regression item");
      }
      for (size_t group_index = 0; group_index < save.item_affix_groups.size(); ++group_index) {
        if (save.item_affix_groups[group_index].gem_index == -1) {
          return group_index;
        }
      }
    }
  }
  throw std::runtime_error("Regression sample needs an item with at least two body affixes");
}

void render_tables(poq::App& app) {
  ImGui::CreateContext();
  ImGuiIO& input = ImGui::GetIO();
  input.IniFilename = nullptr;
  input.LogFilename = nullptr;
  input.DisplaySize = ImVec2(1200, 800);
  input.DeltaTime = 1.0f / 60.0f;
  unsigned char* pixels = nullptr;
  int width = 0;
  int height = 0;
  input.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
  ImGui::NewFrame();
  ImGui::SetNextWindowSize(ImVec2(1100, 720));
  ImGui::Begin("Character table regression");
  poq::render_char_tab(app);
  ImGui::End();
  ImGui::SetNextWindowSize(ImVec2(1100, 720));
  ImGui::Begin("Memory item table regression");
  poq::render_basic_fields(app);
  poq::render_attr_table(app, 200);
  ImGui::End();
  ImGui::SetNextWindowSize(ImVec2(1100, 720));
  ImGui::Begin("Save character table regression");
  poq::render_save_tab(app);
  ImGui::End();
  ImGui::SetNextWindowSize(ImVec2(1100, 720));
  ImGui::Begin("Save item table regression");
  poq::render_save_item_tab(app);
  ImGui::End();
  ImGui::Render();
  ImGui::DestroyContext();
  require(true, "all four table layouts render without a game or graphics backend");
}

void exercise_memory_item_sources() {
  poq::AppItemState state;
  state.current_attrs = {{0x1000, 0x29, 0, 1, 0, 10.0f},
                         {0x2000, 0x29, 0, 1, 0, 20.0f},
                         {0x3000, 0x29, 0, 1, 0, 30.0f}};
  state.has_current_snapshot = true;
  state.attrs = state.current_attrs;
  state.attr_source_indices = {0, 1, 2};
  auto saved = state.attrs;
  saved[1].node_addr = 0x4000;
  saved[2].node_addr = 0x5000;
  saved[1].value = 25.0f;
  saved[2].value = 35.0f;
  // The game shortened A/B/C to A after Read; Save successfully recreates B/C.
  state.adopt_saved_attributes(saved, 1, {3, 0});
  require(state.attr_source_indices == std::vector<std::optional<size_t>>({0, 1, 2}) &&
              state.current_attrs[*state.attr_source_indices[1]].value == 20.0f &&
              state.current_attrs[*state.attr_source_indices[2]].value == 30.0f,
          "recreated physical nodes retain the original Read sources after chain shortening");
  state.adopt_saved_attributes(saved, 3, {3, 0});
  require(state.attr_source_indices == std::vector<std::optional<size_t>>({0, 1, 2}) &&
              state.attrs[1].value == 25.0f && state.current_attrs[1].value == 20.0f,
          "a second Save preserves recreated rows' original values and edited targets");
  state.attrs.push_back({0, 0x40, 0, 1, 0, 100.0f});
  state.attr_source_indices.push_back(std::nullopt);
  state.adopt_saved_attributes(saved, 3, {3, 1});
  require(state.attr_source_indices == std::vector<std::optional<size_t>>({0, 1, 2}),
          "pool exhaustion preserves known source rows without inventing an appended source");
}

void exercise_editor(const char* source_path) {
  TemporaryFile copy;
  require(::CopyFileA(source_path, copy.path.c_str(), FALSE) != 0,
          "regressions use an isolated temporary copy");
  poq::App app;
  app.ensure_gam_data_loaded();
  require(app.gam().gam_cat_loaded && !app.gam().gam_catalog.items.empty() &&
              app.gam().gam_scene_loaded && !app.gam().gam_scene_cat.scenes.empty() &&
              app.gam().gam_item_names_loaded && !app.gam().gam_item_names.map.empty(),
          "all three GAM catalogs load from executable resources without external files");
  auto& save = app.save_state();
  save.save_path = copy.path;
  save.loaded = true;
  poq::save_on_read(app);
  require(save.scene != nullptr && save.read_scene != nullptr && !save.member_names.empty(),
          "explicit read publishes a scene and an independent read snapshot");
  const auto source_bytes = serialize(*save.read_scene);
  const auto labels = save.member_names;
  const auto leader = save.scene->members.front();
  const std::string original_name = save.read_scene->root.name;
  const size_t level_index = field_index("level");
  int64_t original_level = 0;
  require(poq::UseFile::read_field(*save.read_scene, leader, level_index, &original_level),
          "character baseline is readable before editing");
  const int64_t new_level = original_level == 1 ? 2 : 1;
  save.member_fields[level_index] = {new_level, true};
  std::snprintf(save.member_name_buf, sizeof(save.member_name_buf), "%s", "Regression name");
  save.member_identity_dirty = true;

  size_t body_index = select_item_with_affixes(app);
  const poq::SaveItemSnapshot item_baseline = *poq::save_item::current_item_snapshot(save);
  const auto initial_values = save.item_affix_groups[body_index].current_values;
  const float old_affix_value = save.item_affix_groups[body_index].nodes[1].value;
  auto& changed_affix = save.item_affix_groups[body_index].nodes[1];
  changed_affix.value += 7.0f;
  auto* item = poq::save_item::current_item_node(app);
  poq::save_item::patch_item_affix(save, *item, 1, changed_affix);
  std::snprintf(save.item_name_buf, sizeof(save.item_name_buf), "%s", "Pending item name");
  save.item_name_dirty = true;
  poq::save_on_apply(app);

  const auto saved_scene = load_scene(copy.path);
  int64_t saved_level = 0;
  require(poq::UseFile::read_field(saved_scene, leader, level_index, &saved_level) &&
              saved_level == new_level && saved_scene.root.name == "Regression name",
          "actual save handlers publish edited character fields");
  require(serialize(*save.read_scene) == source_bytes &&
              save.read_scene->root.name == original_name && save.member_names == labels,
          "saving preserves original character values and dropdown labels");
  require(poq::save_item::refresh_selected_item(app) && save.item_loaded,
          "saving keeps the selected item available");
  item = poq::save_item::current_item_node(app);
  require(item->name == "Pending item name" && !save.item_name_dirty,
          "save commits active item text without requiring focus loss");
  const auto* snapshot = poq::save_item::current_item_snapshot(save);
  require(snapshot != nullptr && snapshot->name == item_baseline.name &&
              snapshot->fields == item_baseline.fields &&
              save.item_affix_groups[body_index].current_values == initial_values &&
              save.item_affix_groups[body_index].nodes[1].value == old_affix_value + 7.0f,
          "saved item targets and original source values remain distinct");

  save.item_affix_groups[body_index].selected[0] = true;
  poq::save_item::delete_selected_affixes(app, *item);
  require(save.item_affix_groups[body_index].current_values.front() == initial_values[1],
          "deleting a row retains the next original row's source value");
  poq::save_item::add_body_affix(app, *item);
  require(!save.item_affix_groups[body_index].current_values.back().has_value(),
          "new affixes never borrow an unrelated source value");
  poq::save_item::rebuild_item_slots(app, true);
  poq::save_item::load_current_item(app);
  require(save.item_affix_groups[body_index].current_values.front() == initial_values[1] &&
              !save.item_affix_groups[body_index].current_values.back().has_value(),
          "row provenance survives item-list rebuilds");
  poq::save_on_apply(app);
  require(serialize(*save.read_scene) == source_bytes,
          "structural affix saves leave the complete read snapshot unchanged");

  poq::save_item::refresh_selected_item(app);
  TemporaryFile item_template;
  poq::save_item::export_item_template(app, item_template.path);
  item = poq::save_item::current_item_node(app);
  poq::save_item::load_item_template(app, *item, item_template.path);
  const auto& template_values = save.item_affix_groups[body_index].current_values;
  require(std::all_of(template_values.begin(), template_values.end(),
                      [](const auto& value) { return !value.has_value(); }) &&
              serialize(*save.read_scene) == source_bytes,
          "template replacement keeps the original baseline and marks source-less rows");

  render_tables(app);
  poq::save_on_apply(app);
  poq::save_on_read(app);
  require(serialize(*save.read_scene) == load_scene(copy.path).buf && save.member_names == labels,
          "only explicit read advances the baseline while retaining member labels");
  poq::save_item::refresh_selected_item(app);
  require(poq::save_item::current_item_snapshot(save)->name == "Pending item name",
          "explicit read refreshes item baselines from disk");

  const auto before_external_update = serialize(*save.read_scene);
  auto external_scene = load_scene(copy.path);
  std::string error;
  require(poq::UseFile::write_money(external_scene, 123456) &&
              poq::UseFile::save(copy.path, external_scene, error),
          "simulate a game save in the temporary regression file");
  save.member_fields[level_index] = {3, true};
  poq::save_on_apply(app);
  require(serialize(*save.read_scene) == before_external_update &&
              save.member_fields[level_index].dirty &&
              load_scene(copy.path).buf == serialize(external_scene),
          "external changes block saving without replacing baselines or overwriting the file");
  poq::save_on_read(app);
  int64_t money = 0;
  require(poq::UseFile::read_money(*save.read_scene, &money) && money == 123456 &&
              !save.member_fields[level_index].dirty,
          "explicit reread accepts external changes and resets pending targets");
}

}  // namespace

int main(int argument_count, char** arguments) {
  if (argument_count != 2) {
    std::printf("Usage: EditorRt <read-only USE source>\n");
    return 2;
  }
  try {
    exercise_memory_item_sources();
    exercise_editor(arguments[1]);
    std::printf("EditorRt: 0 failures\n");
    return 0;
  } catch (const std::exception& error) {
    if (ImGui::GetCurrentContext() != nullptr) {
      ImGui::DestroyContext();
    }
    std::printf("[FAIL] %s\n", error.what());
    return 1;
  }
}
