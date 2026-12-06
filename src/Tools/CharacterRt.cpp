#include <windows.h>

#include <cstdio>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

#include "Core/Characters.h"
#include "UI/AppCharState.h"

namespace {

int failure_count = 0;

void check(bool passed, const char* description) {
  std::printf("[%s] %s\n", passed ? "PASS" : "FAIL", description);
  if (!passed) {
    ++failure_count;
  }
}

void expect_rejection(const std::function<void()>& operation, const char* description) {
  try {
    operation();
    check(false, description);
  } catch (const std::exception&) {
    check(true, description);
  }
}

const poq::CharFieldCfg& find_field(uint32_t offset, poq::CharKind kind) {
  for (const auto& field : poq::char_fields()) {
    if (field.offset_lo == offset && field.kind == kind) {
      return field;
    }
  }
  throw std::runtime_error("Character regression field was not found.");
}

class CharacterFixture {
public:
  CharacterFixture() {
    if (!memory.open(::GetCurrentProcessId())) {
      throw std::runtime_error("Cannot open the disposable regression process.");
    }
    allocation = memory.alloc(0x4000, 0x50000000);
    memory.write(allocation, std::vector<unsigned char>(0x4000));
    slot = allocation;
    first = allocation + 0x1028;
    second = allocation + 0x2028;
    write_text(allocation + 0x3000, "Alice");
    write_text(allocation + 0x3100, "player");
    write_text(allocation + 0x3200, "Brian");
    write_text(allocation + 0x3300, "member");
    memory.write_u_int32(first, static_cast<uint32_t>(allocation + 0x3000));
    memory.write_u_int32(first + 4, static_cast<uint32_t>(allocation + 0x3100));
    memory.write_u_int32(second, static_cast<uint32_t>(allocation + 0x3200));
    memory.write_u_int32(second + 4, static_cast<uint32_t>(allocation + 0x3300));
    memory.write_u_int32(slot, static_cast<uint32_t>(first - 0x28));
  }

  ~CharacterFixture() { memory.free(allocation); }

  void write_text(uintptr_t address, const std::string& text) {
    std::vector<unsigned char> bytes(text.begin(), text.end());
    bytes.push_back(0);
    memory.write(address, bytes);
  }

  poq::ProcessMemory memory;
  uintptr_t allocation = 0;
  uintptr_t slot = 0;
  uintptr_t first = 0;
  uintptr_t second = 0;
};

void exercise_identity() {
  CharacterFixture fixture;
  auto& memory = fixture.memory;
  const auto target = poq::capture_character_target(memory, fixture.slot, fixture.first, 7);
  poq::require_character_target(memory, target, 7);
  poq::CharValue replacement;
  replacement.lo = 42;
  check(poq::write_char_field(memory, target.address, find_field(0x48, poq::CharKind::Dword),
                              replacement) &&
            memory.read_u_int32(fixture.first + 0x48) == 42,
        "a validated character receives its requested field value");
  memory.write_u_int32(fixture.slot, static_cast<uint32_t>(fixture.second - 0x28));
  expect_rejection(
      [&] {
        poq::require_character_target(memory, target, 7);
        memory.write_u_int32(target.address + 0x48, 99);
      },
      "a team-slot replacement rejects the old form before writing");
  check(memory.read_u_int32(fixture.first + 0x48) == 42 &&
            memory.read_u_int32(fixture.second + 0x48) == 0,
        "rejected stale saves modify neither character");
  memory.write_u_int32(fixture.slot, 0);
  expect_rejection([&] { poq::require_character_target(memory, target, 7); },
                   "an empty team slot invalidates the cached character");
  memory.write_u_int32(fixture.slot, static_cast<uint32_t>(fixture.first - 0x28));
  expect_rejection([&] { poq::require_character_target(memory, target, 8); },
                   "reinitialization invalidates an otherwise identical target");
  auto another_process = target;
  ++another_process.process_id;
  expect_rejection([&] { poq::require_character_target(memory, another_process, 7); },
                   "a character snapshot belongs to its original process");
  auto reused_process_id = target;
  ++reused_process_id.process_creation;
  expect_rejection([&] { poq::require_character_target(memory, reused_process_id, 7); },
                   "a reused PID cannot authorize a character from an earlier process");
  fixture.write_text(fixture.allocation + 0x3000, "Carol");
  expect_rejection([&] { poq::require_character_target(memory, target, 7); },
                   "address reuse with changed identity text is rejected");
  fixture.write_text(fixture.allocation + 0x3000, "Alice");
  fixture.write_text(fixture.allocation + 0x3400, "Alice");
  memory.write_u_int32(fixture.first, static_cast<uint32_t>(fixture.allocation + 0x3400));
  expect_rejection([&] { poq::require_character_target(memory, target, 7); },
                   "identical text at a replacement identity pointer is rejected");
  memory.write_u_int32(fixture.first + 4, static_cast<uint32_t>(fixture.allocation + 0x3500));
  const auto empty_alias = poq::capture_character_target(memory, fixture.slot, fixture.first, 8);
  check(empty_alias.alias.empty(), "a readable empty alias remains a valid identity");
}

void exercise_identity_edits() {
  CharacterFixture fixture;
  auto& memory = fixture.memory;
  const auto original = poq::capture_character_target(memory, fixture.slot, fixture.first, 11);
  const auto& name = find_field(0, poq::CharKind::StringPtr);
  const auto& alias = find_field(4, poq::CharKind::StringPtr);
  const auto& profession = find_field(0x398, poq::CharKind::Enum);
  const auto& gender = find_field(0x10, poq::CharKind::Enum);
  check(name.writable && alias.writable && profession.writable && gender.writable,
        "name, alias, profession and gender are writable without changing their lookup labels");
  poq::CharValue replacement;
  replacement.str = "Carol";
  check(poq::write_char_field(memory, fixture.first, name, replacement),
        "the character name accepts an in-capacity edit");
  replacement.str = "custom";
  check(poq::write_char_field(memory, fixture.first, alias, replacement),
        "the character alias accepts an in-capacity edit");
  expect_rejection([&] { poq::require_character_target(memory, original, 11); },
                   "identity edits invalidate the pre-save identity snapshot");
  const auto adopted = poq::capture_character_target(memory, fixture.slot, fixture.first, 11);
  poq::require_character_target(memory, adopted, 11);
  check(adopted.name == "Carol" && adopted.alias == "custom" &&
            adopted.name_pointer == original.name_pointer &&
            adopted.alias_pointer == original.alias_pointer,
        "recapture adopts edited name and alias at their original pointers");
  for (const auto& enum_value : profession.enum_map) {
    replacement.lo = enum_value.first;
    check(poq::write_char_field(memory, fixture.first, profession, replacement) &&
              memory.read_u_int32(fixture.first + 0x398) == static_cast<uint32_t>(enum_value.first),
          "each profession choice writes its enum value at the profession offset");
  }
  for (const auto& enum_value : gender.enum_map) {
    replacement.lo = enum_value.first;
    check(poq::write_char_field(memory, fixture.first, gender, replacement) &&
              memory.read_u_int32(fixture.first + 0x10) == static_cast<uint32_t>(enum_value.first),
          "each gender choice writes its enum value at the gender offset");
  }
  replacement.lo = 99;
  check(!poq::write_char_field(memory, fixture.first, profession, replacement) &&
            !poq::write_char_field(memory, fixture.first, gender, replacement),
        "undefined profession and gender values are rejected");
  poq::require_character_target(memory, adopted, 11);
  fixture.write_text(fixture.allocation + 0x3100, "other");
  expect_rejection([&] { poq::require_character_target(memory, adopted, 11); },
                   "an external identity change invalidates the adopted snapshot");
}

void exercise_read_snapshots() {
  CharacterFixture fixture;
  const auto& numeric_field = find_field(0x48, poq::CharKind::Dword);
  const auto& pair_field = find_field(0x64, poq::CharKind::Pair);
  const auto& text_field = find_field(0, poq::CharKind::StringPtr);
  size_t numeric_index = 0;
  size_t pair_index = 0;
  size_t text_index = 0;
  for (size_t field_index = 0; field_index < poq::char_fields().size(); ++field_index) {
    const auto& field = poq::char_fields()[field_index];
    if (field.label == numeric_field.label) {
      numeric_index = field_index;
    }
    if (field.label == pair_field.label) {
      pair_index = field_index;
    }
    if (field.label == text_field.label) {
      text_index = field_index;
    }
  }
  fixture.memory.write_u_int32(fixture.first + 0x48, 12);
  fixture.memory.write_u_int32(fixture.second + 0x48, 34);
  poq::AppCharState state;
  state.char_names = {"Alice", "Brian"};
  state.char_labels = {"original Alice label", "original Brian label"};
  state.replace_read_snapshots({{"Alice", poq::read_all_char(fixture.memory, fixture.first)},
                                {"Brian", poq::read_all_char(fixture.memory, fixture.second)}});
  poq::CharValue derived_attack;
  derived_attack.is_pair = true;
  derived_attack.lo = 10001;
  derived_attack.hi = 10002;
  poq::CharWidget unchanged_attack;
  poq::AppCharState::assign_target_widget(unchanged_attack, pair_field, derived_attack);
  check(poq::validate_value(pair_field, derived_attack).has_value() &&
            !poq::AppCharState::target_differs_from_snapshot(unchanged_attack, pair_field,
                                                             derived_attack),
        "an out-of-range game value is excluded when its target was not edited");
  check(!poq::AppCharState::target_differs_from_snapshot(
            state.char_widgets[numeric_index], numeric_field,
            state.current_values.at(numeric_field.label)) &&
            !poq::AppCharState::target_differs_from_snapshot(
                state.char_widgets[text_index], text_field,
                state.current_values.at(text_field.label)),
        "unchanged numeric and identity fields are excluded from a save");
  state.char_widgets[numeric_index].intval = 56;
  std::snprintf(state.char_widgets[text_index].strbuf,
                sizeof(state.char_widgets[text_index].strbuf), "%s", "Carol");
  check(poq::AppCharState::target_differs_from_snapshot(
            state.char_widgets[numeric_index], numeric_field,
            state.current_values.at(numeric_field.label)) &&
            poq::AppCharState::target_differs_from_snapshot(
                state.char_widgets[text_index], text_field,
                state.current_values.at(text_field.label)),
        "edited numeric and identity targets are included in a save");
  state.char_selected = 1;
  state.load_selected_targets();
  check(state.current_values.at(numeric_field.label).lo == 34 &&
            state.char_widgets[numeric_index].intval == 34,
        "selecting another member displays its own Read baseline and target form");
  state.char_widgets[numeric_index].intval = 78;
  poq::CharValue restored;
  restored.is_pair = true;
  restored.lo = 90;
  restored.hi = 100;
  state.update_target_value("Alice", pair_field.label, restored);
  state.update_target_value("Brian", pair_field.label, restored);
  check(state.char_widgets[numeric_index].intval == 78 &&
            state.char_widgets[pair_index].pair_lo == 90 &&
            state.current_values.at(pair_field.label).lo == 0,
        "active restoration updates only its target field and preserves unrelated draft edits");
  state.char_selected = 0;
  state.load_selected_targets();
  check(state.char_widgets[numeric_index].intval == 56 &&
            std::string(state.char_widgets[text_index].strbuf) == "Carol" &&
            state.char_widgets[pair_index].pair_hi == 100 &&
            state.current_values.at(numeric_field.label).lo == 12 &&
            state.current_values.at(text_field.label).str == "Alice" &&
            state.current_values.at(pair_field.label).hi == 0,
        "switching back preserves numeric and identity drafts without refreshing Read values");
  poq::CharValue saved;
  saved.lo = state.char_widgets[numeric_index].intval;
  state.cache_active_targets();
  check(poq::write_char_field(fixture.memory, fixture.first, numeric_field, saved),
        "the draft can be saved through the real character field writer");
  state.char_selected = 1;
  state.load_selected_targets();
  check(state.char_widgets[numeric_index].intval == 78,
        "the other member retains its unsaved target after a save and selection change");
  state.char_selected = 0;
  state.load_selected_targets();
  check(
      state.current_values.at(numeric_field.label).lo == 12 &&
          state.char_widgets[numeric_index].intval == 56 &&
          fixture.memory.read_u_int32(fixture.first + 0x48) == 56 &&
          state.char_labels[0] == "original Alice label",
      "saved memory and target representation change while the Read baseline and label stay fixed");
  state.replace_read_snapshots({{"Alice", poq::read_all_char(fixture.memory, fixture.first)},
                                {"Brian", poq::read_all_char(fixture.memory, fixture.second)}});
  check(state.current_values.at(numeric_field.label).lo == 56 &&
            std::string(state.char_widgets[text_index].strbuf) == "Alice",
        "an explicit reread replaces baselines and resets target forms from that Read");
  state.clear_memory_targets();
  state.load_selected_targets();
  check(state.read_values.empty() && state.member_widgets.empty() && state.current_values.empty() &&
            state.char_widgets.empty() && state.active_widget_member.empty(),
        "clearing targets discards every Read snapshot and member draft");
}

void exercise_selection_snapshots() {
  poq::AppCharState state;
  state.char_names = {"Alice", "Brian"};
  state.char_labels = {"original Alice label", "original Brian label"};
  state.char_selected = 1;
  const auto previous_key = state.char_names[static_cast<size_t>(state.char_selected)];
  state.char_names = {"Brian", "Alice"};
  state.char_labels = {"original Brian label", "original Alice label"};
  state.restore_character_selection(previous_key);
  check(state.char_selected == 0 && state.char_labels[0] == "original Brian label",
        "selection follows the stable key when a reread changes member order");
  state.restore_character_selection("removed member");
  check(state.char_selected == 0, "a removed selection falls back to the first member");
  state.clear_memory_targets();
  check(state.char_labels.empty() && state.char_names.empty() && state.character_session == 1,
        "disconnect discards label snapshots together with their session keys");
}

void exercise_field_guards() {
  CharacterFixture fixture;
  auto& memory = fixture.memory;
  const uintptr_t text = fixture.allocation + 0x3500;
  const std::vector<unsigned char> original{0xb2, 0xe2, 0xca, 0xd4, 0, 0x7e, 0x7d};
  memory.write(text, original);
  memory.write_u_int32(fixture.first + 4, static_cast<uint32_t>(text));
  const auto& alias = find_field(4, poq::CharKind::StringPtr);
  poq::CharValue replacement;
  replacement.str = "abcdef";
  check(!poq::write_char_field(memory, fixture.first, alias, replacement) &&
            memory.read(text, static_cast<int>(original.size())) == original,
        "GBK capacity rejects a longer ASCII name without touching guard bytes");
  replacement.str = "abcd";
  check(poq::write_char_field(memory, fixture.first, alias, replacement) &&
            memory.read(text, 7) == std::vector<unsigned char>({'a', 'b', 'c', 'd', 0, 0x7e, 0x7d}),
        "a fitting identity edit preserves the terminator and neighboring bytes");
  const auto alias_before_blank = memory.read(text, 7);
  replacement.str = " \t";
  check(!poq::write_char_field(memory, fixture.first, alias, replacement) &&
            memory.read(text, 7) == alias_before_blank,
        "a whitespace-only alias is rejected without changing identity bytes");
  const auto target_after_rejection =
      poq::capture_character_target(memory, fixture.slot, fixture.first, 10);
  poq::require_character_target(memory, target_after_rejection, 10);
  check(target_after_rejection.alias == "abcd",
        "rejecting a blank alias leaves identity capture and subsequent writes available");
  auto read_only = find_field(0x48, poq::CharKind::Dword);
  read_only.writable = false;
  replacement.lo = 12;
  check(!poq::write_char_field(memory, fixture.first, read_only, replacement) &&
            memory.read_u_int32(fixture.first + 0x48) == 0,
        "backend write permissions are enforced independently of UI controls");
  replacement.lo = 65536;
  check(!poq::write_char_field(memory, fixture.first, find_field(0x274, poq::CharKind::Word),
                               replacement) &&
            memory.read_word(fixture.first + 0x274) == 0,
        "out-of-range word values cannot wrap into a valid-looking saved value");
  const auto& name = find_field(0, poq::CharKind::StringPtr);
  const auto original_name = memory.read(fixture.allocation + 0x3000, 6);
  replacement.str = "  \t";
  check(!poq::write_char_field(memory, fixture.first, name, replacement) &&
            memory.read(fixture.allocation + 0x3000, 6) == original_name,
        "a blank name is rejected before it can destroy the character identity");
  replacement.str = "\xf0\x9f\x90\x9f";
  check(!poq::write_char_field(memory, fixture.first, name, replacement) &&
            memory.read(fixture.allocation + 0x3000, 6) == original_name,
        "unsupported Unicode cannot silently become a question mark in the game name");
  memory.write_u_int32(fixture.first + 4, static_cast<uint32_t>(fixture.allocation + 0x3600));
  const auto empty_alias = poq::read_char_field(memory, fixture.first, alias);
  check(empty_alias && empty_alias->str.empty(),
        "a readable empty alias is not replaced with placeholder text");
  memory.write_u_int32(fixture.first + 4, 0);
  check(!poq::read_char_field(memory, fixture.first, alias),
        "an unreadable string remains unloaded instead of becoming an editable placeholder");
}

void exercise_lock_restoration() {
  CharacterFixture fixture;
  auto& memory = fixture.memory;
  const auto target = poq::capture_character_target(memory, fixture.slot, fixture.first, 9);
  poq::CharValue original;
  original.is_pair = true;
  original.lo = 12000;
  original.hi = 15000;
  const auto& attack = find_field(0x64, poq::CharKind::Pair);
  std::map<std::string, poq::CharValue> originals{{attack.label, original}};
  memory.write_u_int32(fixture.first + 0x64, 9999);
  memory.write_u_int32(fixture.first + 0x68, 9999);
  poq::restore_character_numeric_fields(memory, target, 9, originals);
  check(originals.empty() && memory.read_u_int32(fixture.first + 0x64) == 12000 &&
            memory.read_u_int32(fixture.first + 0x68) == 15000,
        "unlock restores actual game originals even above the editor's input limit");
  originals = {{attack.label, original}, {"unknown snapshot field", original}};
  expect_rejection([&] { poq::restore_character_numeric_fields(memory, target, 9, originals); },
                   "an invalid restoration entry is reported without dropping its backup");
  check(originals.size() == 1 && originals.count("unknown snapshot field") == 1,
        "successful restorations are removed while failed backups remain retryable");
  originals = {{attack.label, original}};
  memory.write_u_int32(fixture.slot, static_cast<uint32_t>(fixture.second - 0x28));
  expect_rejection([&] { poq::restore_character_numeric_fields(memory, target, 9, originals); },
                   "unlock cannot restore an old character snapshot into a replacement member");
}

}  // namespace

int main() {
  try {
    exercise_read_snapshots();
    exercise_identity();
    exercise_identity_edits();
    exercise_selection_snapshots();
    exercise_field_guards();
    exercise_lock_restoration();
  } catch (const std::exception& error) {
    std::printf("[FAIL] unexpected exception: %s\n", error.what());
    return 1;
  }
  std::printf("CharacterRt: %d failures\n", failure_count);
  return failure_count == 0 ? 0 : 1;
}
