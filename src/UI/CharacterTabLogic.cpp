// 人物修改 Tab —— 读写/校验/无敌·一击必杀锁定(计划 P3 #18.1 自 TabChar.cpp 拆出)。

#include <windows.h>

#include <cerrno>
#include <cstdio>
#include <functional>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "Core/Characters.h"
#include "Core/GameModder.h"
#include "UI/ApiChar.h"
#include "UI/App.h"
#include "UI/AppCfgState.h"
#include "UI/AppCharState.h"

namespace poq {
// ============================================================================
// 属性修改(角色)逻辑(对应 Python main_window.py 的 _on_char_* / _lock_*)
// ============================================================================

// 无敌模式涉及的防御字段(普通防御 + 五行防御)。
const std::set<std::string>& def_labels() {
  static const std::set<std::string> s = {"普通防御", "金防御", "木防御",
                                          "水防御",   "火防御", "土防御"};
  return s;
}
// 一击必杀涉及的攻击字段(普通攻击 + 五行攻击,均为 pair)。
const std::set<std::string>& atk_labels() {
  static const std::set<std::string> s = {"普通攻击", "金攻击", "木攻击",
                                          "水攻击",   "火攻击", "土攻击"};
  return s;
}

namespace {

// 无敌/一击必杀模式下的字段锁定(与字段固有 writable 无关)。
bool is_char_mode_locked(const App& app, const std::string& label) {
  for (const auto& member : app.char_state().def_cache) {
    if (member.second.count(label) != 0u) {
      return true;
    }
  }
  for (const auto& member : app.char_state().hit_cache) {
    if (member.second.count(label) != 0u) {
      return true;
    }
  }
  if (app.char_state().ck_invincible) {
    if (label == "生命" || label == "精气" || label == "闪避率" ||
        (def_labels().count(label) != 0u)) {
      return true;
    }
  }
  if (app.char_state().ck_kill) {
    if (label == "命中率" || (atk_labels().count(label) != 0u)) {
      return true;
    }
  }
  return false;
}

bool run_character_operation(App& app, const std::function<void()>& operation) {
  try {
    const auto& state = app.char_state();
    if (state.character_targets.empty() ||
        state.character_module != app.cfg().cfg.current().hook.module) {
      throw std::runtime_error("人物定位已失效，请重新读取人物属性");
    }
    app.modder().mem().run_while_suspended([&] {
      for (const auto& entry : state.character_targets) {
        require_character_target(app.modder().mem(), entry.second, state.character_session);
      }
      operation();
    });
    return true;
  } catch (const std::exception& error) {
    // Keep originals and their identities available for a later restoration attempt.
    app.char_state().ck_invincible = false;
    app.char_state().ck_kill = false;
    app.char_state().lock_accum = 0.0f;
    app.char_state().char_status = "人物操作失败，锁定已停止。";
    if (!app.char_state().def_cache.empty() || !app.char_state().hit_cache.empty()) {
      app.char_state().char_status += "原值保留待恢复。";
    }
    app.char_state().char_status += sanitize(error.what(), !app.hidden);
    app.set_status(app.char_state().char_status);
    return false;
  }
}

bool write_and_verify_character_field(ProcessMemory& memory, uintptr_t base,
                                      const CharFieldCfg& field, const CharValue& value) {
  if (!write_char_field(memory, base, field, value)) {
    return false;
  }
  const auto actual = read_char_field(memory, base, field);
  if (!actual.has_value()) {
    return false;
  }
  if (field.kind == CharKind::StringPtr) {
    return actual->str == value.str;
  }
  return actual->lo == value.lo && (field.kind != CharKind::Pair || actual->hi == value.hi);
}

bool character_target_matches(const CharacterTarget& before, const CharacterTarget& after) {
  return before.process_id == after.process_id &&
         before.process_creation == after.process_creation && before.session == after.session &&
         before.address == after.address && before.slot_address == after.slot_address &&
         before.name_pointer == after.name_pointer && before.alias_pointer == after.alias_pointer &&
         before.name == after.name && before.alias == after.alias;
}

bool character_process_exited(ProcessMemory& memory) {
  if (!memory.is_open()) {
    return true;
  }
  HANDLE process =
      ::OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, memory.target_pid());
  if (process == nullptr) {
    return ::GetLastError() == ERROR_INVALID_PARAMETER;
  }
  bool exited = ::WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
  FILETIME creation{}, exit_time{}, kernel_time{}, user_time{};
  if (!exited &&
      (::GetProcessTimes(process, &creation, &exit_time, &kernel_time, &user_time) != 0)) {
    const uint64_t creation_time =
        (static_cast<uint64_t>(creation.dwHighDateTime) << 32) | creation.dwLowDateTime;
    try {
      exited = creation_time != memory.process_creation_time();
    } catch (const std::exception&) {
      // An unavailable identity is not evidence that the original process exited.
    }
  }
  ::CloseHandle(process);
  return exited;
}

void update_restored_widget(App& app, const std::string& member, const std::string& label,
                            const CharValue& value) {
  app.char_state().update_target_value(member, label, value);
}

// Called only inside one suspended operation. Unreadable identities remain retryable;
// proven replacements are discarded without writing to the replacement character.
void restore_lock_cache(App& app, std::map<std::string, std::map<std::string, CharValue>>& cache,
                        bool fill_vitals, std::string& failures) {
  auto& state = app.char_state();
  auto& memory = app.modder().mem();
  for (auto member = cache.begin(); member != cache.end();) {
    auto& originals = member->second;
    try {
      const auto& target = state.character_targets.at(member->first);
      if (target.session != state.character_session || memory.target_pid() != target.process_id ||
          memory.process_creation_time() != target.process_creation ||
          memory.read_u_int32(target.slot_address) != target.address - 0x28 ||
          !character_target_matches(
              target, capture_character_target(memory, target.slot_address, target.address,
                                               target.session))) {
        member = cache.erase(member);
        continue;
      }
      auto attempted = originals;
      if (fill_vitals) {
        for (const auto& label : {"生命", "精气"}) {
          auto value = attempted.find(label);
          if (value == attempted.end()) {
            continue;
          }
          try {
            const auto& field = char_fields()[static_cast<size_t>(find_char_field(label))];
            const auto maximum = memory.read_u_int32(target.address + field.offset_hi);
            value->second.lo = static_cast<int>(maximum);
            value->second.hi = static_cast<int>(maximum);
          } catch (const std::exception&) {
            attempted.erase(value);
          }
        }
      }
      const auto requested = attempted;
      try {
        restore_character_numeric_fields(memory, target, state.character_session, attempted);
      } catch (const std::exception&) {
        // The helper removes successes even when another field fails.
      }
      for (const auto& field : requested) {
        if (attempted.count(field.first) == 0u) {
          update_restored_widget(app, member->first, field.first, field.second);
          originals.erase(field.first);
        }
      }
    } catch (const std::exception&) {
      // A read or write failure does not establish that this identity was replaced.
    }
    if (originals.empty()) {
      member = cache.erase(member);
    } else {
      failures += " " + member->first;
      ++member;
    }
  }
}

}  // namespace

bool release_character_locks(App& app) {
  auto& state = app.char_state();
  state.ck_invincible = false;
  state.ck_kill = false;
  state.lock_accum = 0.0f;
  if (state.def_cache.empty() && state.hit_cache.empty()) {
    return true;
  }
  if (character_process_exited(app.modder().mem())) {
    state.def_cache.clear();
    state.hit_cache.clear();
    state.clear_memory_targets();
    state.char_status = "原连接已关闭或游戏已退出，锁定已停止。";
    app.set_status(state.char_status);
    return true;
  }
  std::string failures;
  try {
    app.modder().mem().run_while_suspended([&] {
      restore_lock_cache(app, state.def_cache, true, failures);
      restore_lock_cache(app, state.hit_cache, false, failures);
    });
  } catch (const std::exception& error) {
    failures = sanitize(error.what(), !app.hidden);
  }
  if (!state.def_cache.empty() || !state.hit_cache.empty()) {
    state.char_status = "锁定已停止，部分原值尚未恢复，请点击读取属性或初始化重试。" + failures;
    app.set_status(state.char_status);
    return false;
  }
  state.char_status = "人物锁定已解除，原值已恢复；身份变化的角色已跳过。";
  app.set_status(state.char_status);
  return true;
}

bool is_char_field_editable(const App& app, const CharFieldCfg& field) {
  if (!field.writable) {
    return false;
  }
  return !is_char_mode_locked(app, field.label);
}

// 按 label 查 char_fields 索引(找不到返回 -1)。
int find_char_field(const std::string& label) {
  const auto& fs = char_fields();
  for (size_t i = 0; i < fs.size(); ++i) {
    if (fs[i].label == label) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

// Restore the selected member's Read snapshot and target draft without process reads.
void rebuild_char_widgets(App& app) {
  app.char_state().load_selected_targets();
}

// 读取全部队员:用固定偏移定位(按当前模式的引擎模块选偏移表),填充下拉框 + 全局属性。
void on_char_read(App& app) {
  if (!release_character_locks(app)) {
    return;
  }
  if (!app.modder().mem().is_open()) {
    app.char_state().clear_memory_targets();
    app.char_state().char_status = "请先点击\"初始化\"。";
    app.set_status("请先点击\"初始化\"。");
    return;
  }
  std::vector<std::string> slot_probe;
  try {
    const std::string module = app.cfg().cfg.current().hook.module;
    const std::string previous_selection =
        (app.char_state().char_selected >= 0 &&
         static_cast<size_t>(app.char_state().char_selected) < app.char_state().char_names.size())
            ? app.char_state().char_names[static_cast<size_t>(app.char_state().char_selected)]
            : "";
    std::vector<LocatedMember> located;
    std::map<uintptr_t, std::string> retained_keys;
    std::vector<CharacterTarget> retained_targets;
    std::map<std::string, std::string> previous_labels;
    for (size_t member_index = 0; member_index < app.char_state().char_names.size();
         ++member_index) {
      if (member_index < app.char_state().char_labels.size()) {
        previous_labels.emplace(app.char_state().char_names[member_index],
                                app.char_state().char_labels[member_index]);
      }
    }
    std::map<std::string, CharacterTarget> targets;
    std::vector<std::string> member_keys;
    std::vector<std::string> member_labels;
    std::map<std::string, std::map<std::string, CharValue>> member_values;
    std::map<std::string, CharValue> global_values;
    app.modder().mem().run_while_suspended([&] {
      if (app.char_state().character_module == module) {
        for (const auto& entry : app.char_state().character_targets) {
          try {
            require_character_target(app.modder().mem(), entry.second,
                                     app.char_state().character_session);
            retained_targets.push_back(entry.second);
            retained_keys.emplace(entry.second.slot_address, entry.first);
          } catch (const std::exception&) {
            // Replacements must pass discovery again and receive their own label.
          }
        }
      }
      located = locate_by_offsets(app.modder().mem(), app.modder().pid(), module,
                                  app.char_state().char_filter, retained_targets);
      if (!app.hidden) {
        slot_probe = probe_slot_names(app.modder().mem(), app.modder().pid(), module);
      }
      if (located.empty()) {
        throw std::runtime_error("未定位到队员，可尝试取消过滤后再次读取属性");
      }
      for (const auto& member : located) {
        const auto retained_key = retained_keys.find(member.slot_address);
        std::string key = retained_key != retained_keys.end() ? retained_key->second : member.name;
        if (retained_key == retained_keys.end()) {
          size_t discriminator = 0;
          while (targets.count(key) != 0u || app.char_state().character_targets.count(key) != 0u) {
            key = member.name + "##" + std::to_string(member.slot_address) + "-" +
                  std::to_string(++discriminator);
          }
        }
        const auto previous_label = previous_labels.find(key);
        if (retained_key != retained_keys.end() && previous_label != previous_labels.end()) {
          member_labels.push_back(previous_label->second);
        } else {
          const auto profession = known_members().find(member.name);
          const std::string profession_label =
              profession != known_members().end() ? profession->second + "-" : "";
          member_labels.push_back("角色" + std::to_string(member_keys.size() + 1) + "-" +
                                  profession_label + member.name + "-" +
                                  (member.alias.empty() ? "?" : member.alias));
        }
        member_keys.push_back(key);
        targets[key] = capture_character_target(app.modder().mem(), member.slot_address,
                                                member.address, app.char_state().character_session);
        require_character_target(app.modder().mem(), targets.at(key),
                                 app.char_state().character_session);
        member_values[key] = read_all_char(app.modder().mem(), member.address);
      }
      global_values = read_global_char(app.modder().mem(), located.front().address);
    });
    app.char_state().character_targets = std::move(targets);
    app.char_state().character_module = module;
    app.char_state().char_slot_probe = std::move(slot_probe);
    app.char_state().char_addrs.clear();
    app.char_state().char_names = std::move(member_keys);
    app.char_state().char_labels = std::move(member_labels);
    app.char_state().char_aliases.clear();
    for (size_t member_index = 0; member_index < located.size(); ++member_index) {
      const auto& member = located[member_index];
      app.char_state().char_addrs[app.char_state().char_names[member_index]] = member.address;
      app.char_state().char_aliases.push_back(member.alias);  // 与名字同下标
    }
    // 选中保持: 还在列表里就维持原选择; 不在(角色离队/被过滤)才默认第一项
    app.char_state().restore_character_selection(previous_selection);
    app.char_state().money_buf[0] = '\0';
    const auto money = global_values.find("金钱");
    app.char_state().money_loaded = money != global_values.end();
    if (app.char_state().money_loaded) {
      app.char_state().money_current_value = money->second.lo;
      std::snprintf(app.char_state().money_buf, sizeof(app.char_state().money_buf), "%d",
                    money->second.lo);
    }
    app.char_state().replace_read_snapshots(std::move(member_values));
    app.char_state().char_status = "已定位 " + std::to_string(located.size()) + " 人。";
    app.set_status("读取完成:定位 " + std::to_string(located.size()) + " 人。");
  } catch (const std::exception& ex) {
    app.char_state().clear_memory_targets();
    app.char_state().char_slot_probe = std::move(slot_probe);
    app.char_state().char_status = "读取失败:" + sanitize(ex.what(), !app.hidden);
    app.set_status("读取失败:" + sanitize(ex.what(), !app.hidden));
  }
}

// 保存当前选中角色属性:收集 -> 校验(有非法则整体拒绝) -> 写入。
void on_char_save(App& app) {
  if (!app.modder().mem().is_open()) {
    app.set_status("请先点击\"初始化\"。");
    return;
  }
  if (app.char_state().char_addrs.empty()) {
    app.set_status("请先\"读取属性\"定位队员。");
    return;
  }
  if (app.char_state().char_widgets.size() != char_fields().size()) {
    app.set_status("人物字段尚未读取，请先读取属性。");
    return;
  }
  if (app.char_state().char_selected < 0 ||
      static_cast<size_t>(app.char_state().char_selected) >= app.char_state().char_names.size()) {
    app.set_status("请先选择角色。");
    return;
  }
  const std::string& name =
      app.char_state().char_names[static_cast<size_t>(app.char_state().char_selected)];
  app.char_state().cache_active_targets();
  uintptr_t base = app.char_state().char_addrs[name];
  // Only write fields changed from the explicit Read baseline. Game-derived values
  // can exceed the editor's input limits and must not invalidate unrelated edits.
  std::map<std::string, CharValue> values;
  int skipped_unloaded = 0;
  for (size_t i = 0; i < char_fields().size(); ++i) {
    const auto& f = char_fields()[i];
    const CharWidget& w = app.char_state().char_widgets[i];
    const auto original = app.char_state().current_values.find(f.label);
    if (!is_char_field_editable(app, f) || !w.loaded ||
        original == app.char_state().current_values.end()) {
      ++skipped_unloaded;
      continue;
    }
    if (!AppCharState::target_differs_from_snapshot(w, f, original->second)) {
      continue;
    }
    CharValue v;
    if (f.kind == CharKind::StringPtr) {
      v.str = w.strbuf;
    } else if (f.kind == CharKind::Pair) {
      v.is_pair = true;
      v.lo = w.pair_lo;
      v.hi = w.pair_hi;
    } else {
      v.lo = w.intval;
    }
    values[f.label] = v;
  }
  if (values.empty()) {
    app.char_state().char_status = "没有待保存的修改；当前属性值需点击“读取属性”刷新。";
    app.set_status(app.char_state().char_status);
    return;
  }
  // 2) 校验收集到的字段(有非法则弹窗并拒绝,整次不写)
  std::vector<std::string> errors;
  for (const auto& f : char_fields()) {
    auto vit = values.find(f.label);
    if (vit == values.end()) {
      continue;  // 未收集(只读/未加载)
    }
    auto err = validate_value(f, vit->second);
    if (err) {
      errors.push_back(*err);
    }
  }
  if (!errors.empty()) {
    std::string msg = "以下字段不合法,未保存:\n\n";
    for (const auto& e : errors) {
      msg += e + "\n";
    }
    msg_box("校验失败", msg, MB_ICONERROR);
    app.set_status("校验失败,未保存:" + name + "。");
    return;
  }
  // 3) 校验通过,逐字段写入并统计失败(计划 P2 #11: 部分失败要如实报告)
  int saved = 0;
  std::vector<std::string> failed;
  if (!run_character_operation(app, [&] {
        for (const auto& field : char_fields()) {
          const auto value = values.find(field.label);
          if (value == values.end()) {
            continue;
          }
          if (write_and_verify_character_field(app.modder().mem(), base, field, value->second)) {
            ++saved;
          } else {
            failed.push_back(field.label);
          }
        }
        // Name/alias edits are in-place; adopt our own identity edits while the object is paused.
        auto& target = app.char_state().character_targets.at(name);
        target = capture_character_target(app.modder().mem(), target.slot_address, target.address,
                                          target.session);
      })) {
    return;
  }
  std::string tail_msg;
  if (skipped_unloaded > 0) {
    tail_msg =
        "\n\n跳过 " + std::to_string(skipped_unloaded) + " 个字段(只读、锁定或读取失败, 未写入)";
  }
  if (!failed.empty()) {
    std::string m = "成功写入并回读核对 " + std::to_string(saved) + " 个,失败 " +
                    std::to_string(failed.size()) + " 个。\n失败字段:";
    for (const auto& f : failed) {
      m += " " + f;
    }
    m += tail_msg;
    m += "，移动速度和视野需要切换场景（进入任意房间）后生效";
    app.char_state().char_status = "保存部分失败:" + name;
    app.set_status("保存部分失败:" + name + "。");
    msg_box("保存完成(部分失败)", m, MB_ICONWARNING);
    return;
  }
  app.char_state().char_status = "保存完成:" + name + " " + std::to_string(saved) +
                                 " 个字段已写入并回读核对；当前属性值保留读取快照。";
  app.set_status(app.char_state().char_status);
  msg_box("保存完成",
          "请存档后重新读档查看变化，部分属性词条可能因道具属性加成与设定值不同" + tail_msg +
              "，移动速度和视野需要切换场景（进入任意房间）后生效",
          MB_ICONINFORMATION);
}

// 修改金钱按钮:校验后仅写第 1 人 +0x2C。
void on_money_apply(App& app) {
  if (!app.modder().mem().is_open() || app.char_state().char_addrs.empty() ||
      !app.char_state().money_loaded) {
    app.set_status("请先初始化并读取属性。");
    return;
  }
  const auto& gf = global_fields().front();  // 金钱
  std::string t = trim(app.char_state().money_buf);
  char* end = nullptr;
  errno = 0;
  long long val = std::strtoll(t.c_str(), &end, 10);
  if (errno == ERANGE || end == t.c_str() || *end != '\0' || val < 0 || val > 99999999) {
    msg_box("输入错误", "金钱必须是整数(0 ~ 99999999)。", MB_ICONWARNING);
    return;
  }
  CharValue v;
  v.lo = static_cast<int>(val);
  auto err = validate_value(gf, v);
  if (err) {
    msg_box("输入错误", *err, MB_ICONWARNING);
    return;
  }
  const std::string& first = app.char_state().char_names.front();
  // 计划 P2(#12): 单字段路径也要检查写入结果, 不能忽略失败仍提示成功
  bool written = false;
  if (!run_character_operation(app, [&] {
        written = write_and_verify_character_field(app.modder().mem(),
                                                   app.char_state().char_addrs.at(first), gf, v);
      })) {
    return;
  }
  if (!written) {
    app.set_status("金钱写入或回读核对失败。");
    msg_box("写入失败", "金钱写入或回读核对失败(目标进程可能已退出或页面不可写)。", MB_ICONERROR);
    return;
  }
  app.char_state().char_status = "金钱已写入并回读核对；当前属性值保留读取快照。";
  app.set_status(app.char_state().char_status);
  msg_box("金钱已修改", "修改后丢弃金钱、购买商品、捡起金钱，数额才会更新", MB_ICONINFORMATION);
}

// ---- 无敌 / 一击必杀锁 ----
// 立即把已启用锁的字段写为 9999(对所有队员,不等定时器)。
void lock_write_once(App& app) {
  if (!app.modder().mem().is_open()) {
    app.char_state().ck_invincible = false;
    app.char_state().ck_kill = false;
    app.char_state().char_status = "连接已关闭，锁定已停止，原值保留待恢复。";
    app.set_status(app.char_state().char_status);
    return;
  }
  if (app.char_state().char_addrs.empty()) {
    return;
  }
  if (!app.char_state().ck_invincible && !app.char_state().ck_kill) {
    return;
  }
  // 计划 260929 #13: 用户主动写入不能静默吞失败 —— 统计并上报(仍逐字段尽力写,
  // 单个字段失败不中断锁定)。
  int ok_n = 0, fail_n = 0;
  if (!run_character_operation(app, [&] {
        for (const auto& kv : app.char_state().char_addrs) {
          uintptr_t base = kv.second;
          try {
            if (app.char_state().ck_invincible) {
              app.modder().mem().write_u_int32(base + 0x30, 9999);  // 当前生命
              app.modder().mem().write_u_int32(base + 0x38, 9999);  // 当前精气
              for (const auto& f : char_fields()) {
                if (def_labels().count(f.label) || f.label == "闪避率") {
                  CharValue v;
                  v.lo = 9999;
                  if (write_char_field(app.modder().mem(), base, f, v)) {
                    ++ok_n;
                  } else {
                    ++fail_n;
                  }
                }
              }
            }
            if (app.char_state().ck_kill) {
              for (const auto& f : char_fields()) {
                if (atk_labels().count(f.label)) {
                  CharValue v;
                  v.is_pair = true;
                  v.lo = 9999;
                  v.hi = 9999;
                  if (write_char_field(app.modder().mem(), base, f, v)) {
                    ++ok_n;
                  } else {
                    ++fail_n;
                  }
                } else if (f.label == "命中率") {
                  CharValue v;
                  v.lo = 9999;
                  if (write_char_field(app.modder().mem(), base, f, v)) {
                    ++ok_n;
                  } else {
                    ++fail_n;
                  }
                }
              }
            }
          } catch (const std::exception&) {
            ++fail_n;  // 该角色整体不可写(如已退出地图), 继续其余角色
          }
        }
      })) {
    return;
  }
  if (fail_n > 0) {
    app.set_status("锁定写入: 成功 " + std::to_string(ok_n) + " 个, 失败 " +
                   std::to_string(fail_n) + " 个(角色可能未加载)");
  }
}

namespace {

void toggle_character_lock(App& app, bool checked, bool invincible) {
  auto& state = app.char_state();
  bool& enabled = invincible ? state.ck_invincible : state.ck_kill;
  auto& cache = invincible ? state.def_cache : state.hit_cache;
  // The checkbox caller already assigned the requested value. Commit enablement
  // only after every original has been captured successfully.
  enabled = false;
  if (!checked) {
    std::string failures;
    try {
      app.modder().mem().run_while_suspended(
          [&] { restore_lock_cache(app, cache, invincible, failures); });
    } catch (const std::exception& error) {
      failures = sanitize(error.what(), !app.hidden);
    }
    if (!cache.empty()) {
      // Stop both timers during partial recovery, including the other active mode.
      state.ck_invincible = false;
      state.ck_kill = false;
      state.lock_accum = 0.0f;
      state.char_status = "锁定已停止，部分原值尚未恢复，请点击读取属性重试。" + failures;
    } else {
      state.char_status = std::string(invincible ? "无敌模式" : "一击必杀") +
                          "已解除，原值已恢复；身份变化的角色已跳过。";
    }
    app.set_status(state.char_status);
    return;
  }
  if (!cache.empty() || (!state.ck_invincible && !state.def_cache.empty()) ||
      (!state.ck_kill && !state.hit_cache.empty())) {
    // A new enable request must never replace originals retained after a failure.
    release_character_locks(app);
    return;
  }
  std::map<std::string, std::map<std::string, CharValue>> originals;
  if (!run_character_operation(app, [&] {
        for (const auto& member : state.char_addrs) {
          for (const auto& field : char_fields()) {
            const bool locked_field =
                invincible ? (def_labels().count(field.label) != 0u || field.label == "闪避率" ||
                              field.label == "生命" || field.label == "精气")
                           : (atk_labels().count(field.label) != 0u || field.label == "命中率");
            if (!locked_field) {
              continue;
            }
            const auto value = read_char_field(app.modder().mem(), member.second, field);
            if (!value) {
              throw std::runtime_error("无法备份人物属性，未启用锁定");
            }
            originals[member.first][field.label] = *value;
          }
        }
      })) {
    return;
  }
  cache = std::move(originals);
  enabled = true;
  state.char_status = std::string(invincible ? "无敌模式" : "一击必杀") + "已启用。";
  app.set_status(state.char_status);
  lock_write_once(app);
}

}  // namespace

void on_invincible_toggled(App& app, bool checked) {
  toggle_character_lock(app, checked, true);
}

void on_kill_toggled(App& app, bool checked) {
  toggle_character_lock(app, checked, false);
}

// 锁定时器:每 500ms 把已启用锁的字段写回 9999(对所有队员)。
void tick_lock(App& app, float dt) {
  if (!app.char_state().ck_invincible && !app.char_state().ck_kill) {
    app.char_state().lock_accum = 0.0f;
    return;
  }
  app.char_state().lock_accum += dt;
  if (app.char_state().lock_accum < 0.5f) {
    return;
  }
  app.char_state().lock_accum = 0.0f;
  lock_write_once(app);
}
}  // namespace poq
