// 道具修改 Tab —— 读/写/模板/复制逻辑(计划 P3 #18 自 TabChar.cpp 拆出)。

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <utility>

#include "Core/GameModder.h"
#include "Core/JsonTemplate.h"
#include "Core/OffsetsConfig.h"
#include "UI/ApiChar.h"
#include "UI/App.h"
#include "UI/AppCfgState.h"
#include "UI/AppItemState.h"
#include "UI/ItemCaptureState.h"

namespace poq {

static void apply_copy_prev_item(App& app, bool withIdent, const GameModder::ItemTarget& target);
static void apply_loaded_tpl(App& app, const TemplateLoadResult& res, bool withIdent);
void fill_basic(App& app, const BasicState& st) {
  for (size_t i = 0; i < app.cfg().basic_fields.size(); ++i) {
    const auto& f = app.cfg().basic_fields[i];
    AppItemState::BasicWidget& w = app.item().basic[i];
    if (f.type == "string_ptr") {
      auto it = st.strs.find(f.label);
      if (it != st.strs.end()) std::snprintf(w.strbuf, sizeof(w.strbuf), "%s", it->second.c_str());
    } else {
      auto it = st.ints.find(f.label);
      if (it != st.ints.end()) {
        if (w.is_enum)
          w.enum_val = it->second;
        else
          w.intval = it->second;
      }
    }
  }
}

// 把界面上的 道具名字/道具别名/类型 记进快照(供"复制上一件物品"按需复制)
void snapshot_names(App& app) {
  app.item().last_name.clear();
  app.item().last_alias.clear();
  app.item().last_type = -1;
  for (size_t i = 0; i < app.cfg().basic_fields.size() && i < app.item().basic.size(); ++i) {
    const std::string& lb = app.cfg().basic_fields[i].label;
    if (lb == "道具名字")
      app.item().last_name = app.item().basic[i].strbuf;
    else if (lb == "道具别名")
      app.item().last_alias = app.item().basic[i].strbuf;
    else if (lb == "类型")
      app.item().last_type =
          app.item().basic[i].is_enum ? app.item().basic[i].enum_val : app.item().basic[i].intval;
  }
}

// 字段值的可读显示: 枚举字段(如 类型/五行)显示成"值：名字", 与下拉框一致; 其它直接数字。
std::string field_value_display(const App& app, const char* label, int v) {
  for (const auto& f : app.cfg().cfg.current().basic_fields) {
    if (f.label != label) continue;
    auto it = f.enum_map.find(v);
    if (it != f.enum_map.end())
      return f.enum_display_value ? (std::to_string(v) + "：" + it->second) : it->second;
    break;
  }
  return std::to_string(v);
}

BasicState collect_basic_state(const App& app) {
  BasicState st;
  for (size_t i = 0; i < app.cfg().basic_fields.size(); ++i) {
    const auto& f = app.cfg().basic_fields[i];
    const AppItemState::BasicWidget& w = app.item().basic[i];
    if (f.type == "string_ptr")
      st.strs[f.label] = w.strbuf;
    else if (w.is_enum)
      st.ints[f.label] = w.enum_val;
    else
      st.ints[f.label] = w.intval;
  }
  return st;
}

// Publish basic fields and the complete affix list together after checking the captured identity.
void read_from_base(App& app, const GameModder::ItemTarget& target) {
  app.item().clear_current_snapshot();
  app.item().loaded_target.reset();
  const uintptr_t ib = target.base;
  BasicState basic;
  std::vector<ItemProperty> attributes;
  app.modder().mem().run_while_suspended([&] {
    app.modder().require_item_target(target);
    basic = app.modder().read_basic_fields(ib);
    attributes = app.modder().read_attributes(ib);
  });
  app.item().current_basic = basic;
  app.item().current_attrs = attributes;
  app.item().has_current_snapshot = true;
  app.item().current_snapshot_target = target;
  fill_basic(app, basic);
  app.item().attrs = attributes;
  app.item().attr_source_indices.resize(attributes.size());
  for (size_t row_index = 0; row_index < attributes.size(); ++row_index) {
    app.item().attr_source_indices[row_index] = row_index;
  }
  app.item().attr_sel.assign(app.item().attrs.size(), false);
  app.item().last_attrs = app.item().attrs;  // 快照:供"复制上一件物品"用
  snapshot_names(app);                       // 名字/别名也快照(复制时询问是否带过来)
  app.item().last_item_base = ib;
  app.item().loaded_target = target;
  if (!app.hidden) {
    app.set_status("读取完成。物品基址 = 0x" + hex8(ib) + ",属性 " +
                   std::to_string(app.item().attrs.size()) + " 条。");
  } else {
    app.set_status("读取完成,属性 " + std::to_string(app.item().attrs.size()) + " 条。");
  }
}

void on_read(App& app) {
  app.item().clear_current_snapshot();
  app.item().loaded_target.reset();
  if (!app.modder().mem().is_open()) {
    app.set_status("请先点击\"初始化\"。");
    return;
  }
  try {
    app.modder().begin_item_capture();
    std::snprintf(app.item().raw_addr, sizeof(app.item().raw_addr), "0x%s",
                  hex8(app.modder().cur_item_slot_addr()).c_str());
    const auto target = app.modder().capture_item_target();
    read_from_base(app, target);
  } catch (const std::exception& ex) {
    std::string msg = sanitize(ex.what(), !app.hidden);
    msg_box("读取失败", msg, MB_ICONERROR);
    app.set_status("读取失败:" + msg);
  }
}

void tick_item_read(App& app) {
  if (!app.item().loaded_target) {
    return;
  }
  if (!app.modder().mem().is_open()) {
    app.item().loaded_target.reset();
    return;
  }
  try {
    refresh_item_capture_state(app.modder(), app.item().loaded_target);
  } catch (const std::exception& ex) {
    app.item().loaded_target.reset();
    app.set_status("物品已变化, 保存已停用, 请重新读取。" + sanitize(ex.what(), !app.hidden));
  }
}

void on_save(App& app) {
  if (!app.modder().mem().is_open()) {
    app.set_status("请先点击\"初始化\"。");
    return;
  }
  auto props = app.item().attrs;
  try {
    if (!app.item().loaded_target) {
      throw std::runtime_error("请先成功读取当前物品的属性, 再保存");
    }
    const auto target = *app.item().loaded_target;
    const uintptr_t ib = target.base;
    BasicState bs = collect_basic_state(app);
    BasicState saved_basic;
    std::vector<ItemProperty> saved_attributes;
    size_t existing_row_count = 0;
    std::pair<int, int> written_skipped;
    app.modder().mem().run_while_suspended([&] {
      app.modder().require_item_target(target);
      // Reject incomplete chains before any basic writes and identify the non-skippable prefix.
      existing_row_count = app.modder().read_attributes(ib).size();
      app.modder().write_basic_fields(ib, bs);
      written_skipped = app.modder().write_attributes(ib, props);
      saved_basic = app.modder().read_basic_fields(ib);
      saved_attributes = app.modder().read_attributes(ib);
    });
    app.item().adopt_saved_attributes(std::move(saved_attributes), existing_row_count,
                                      written_skipped);
    fill_basic(app, saved_basic);
    int written = written_skipped.first;
    int skipped = written_skipped.second;
    // 保存成功后刷新快照(含用户编辑后的值),供"复制上一件物品"用。
    app.item().attr_sel.assign(app.item().attrs.size(), false);
    app.item().last_attrs = app.item().attrs;
    snapshot_names(app);
    app.item().last_item_base = ib;
    std::string msg = "已写入内存并回读:基础属性 " +
                      std::to_string(bs.ints.size() + bs.strs.size()) + " 项,属性 " +
                      std::to_string(written) + " 条已写入。";
    if (skipped > 0) {
      msg += "(" + std::to_string(skipped) + " 条新增属性因节点池无空闲槽被跳过)";
      msg_box("部分属性未写入",
              "有 " + std::to_string(skipped) +
                  " 条新增属性因节点池无空闲槽被跳过。\n"
                  "可点击\"重置节点池\"启用新的空闲节点池后重试。\n"
                  "已写入的属性不受影响。",
              MB_ICONWARNING);
    }
    msg += "当前属性值仍保留读取快照。游戏效果待刷新,请把物品扔到地上再捡起。";
    app.set_status(msg);
    msg_box("内存写入完成", "已回读内存,游戏效果待刷新。请把物品扔到地上再捡起。",
            MB_ICONINFORMATION);
  } catch (const std::exception& ex) {
    std::string msg = sanitize(ex.what(), !app.hidden);
    msg_box("保存失败", msg, MB_ICONERROR);
    app.set_status("保存失败:" + msg);
  }
}

// 把缓存的上一件物品属性写到当前物品:
// 现有节点原位覆盖(前 min(m,k) 条),多出来的词条从节点池分配接到链尾,
// 少了则截断。名字/别名/类型按用户选择决定是否一起写。
void on_copy_prev_item(App& app) {
  if (!app.modder().mem().is_open()) {
    app.set_status("请先点击\"初始化\"。");
    return;
  }
  if (app.item().last_attrs.empty()) {
    app.set_status("还没有读取过任何物品的属性,无法复制。");
    return;
  }
  // 先问名字/别名/类型要不要一起复制, 再动手(取消 = 什么都不做)
  std::string q = "上一件物品:";
  if (!app.item().last_name.empty()) q += "\n  名字: " + app.item().last_name;
  if (!app.item().last_alias.empty()) q += "\n  别名: " + app.item().last_alias;
  if (app.item().last_type >= 0)
    q += "\n  类型: " + field_value_display(app, "类型", app.item().last_type);
  GameModder::ItemTarget target;
  try {
    target = app.modder().capture_item_target();
  } catch (const std::exception& error) {
    app.set_status("复制失败:" + sanitize(error.what(), !app.hidden));
    return;
  }
  ask_include_ident(
      app, "复制上一件物品", q, "这三项(名字/别名/类型)要不要一起复制过来？词条一定复制。",
      "已取消复制上一件物品(什么都没改)。",
      [&app, target](bool with_ident) { apply_copy_prev_item(app, with_ident, target); });
}

// 真正做"复制上一件物品": withIdent=true 连名字/别名/类型一起写。
static void apply_copy_prev_item(App& app, bool withIdent, const GameModder::ItemTarget& target) {
  try {
    const uintptr_t ib = target.base;
    const auto& snapshot_target = app.item().current_snapshot_target;
    const bool keep_read_snapshot = app.item().has_current_snapshot && snapshot_target &&
                                    snapshot_target->base == target.base &&
                                    snapshot_target->session == target.session &&
                                    snapshot_target->capture_serial == target.capture_serial &&
                                    snapshot_target->position == target.position &&
                                    snapshot_target->identity == target.identity;
    BasicState before_copy_basic;
    std::vector<ItemProperty> before_copy_attributes;
    BasicState current_basic;
    std::vector<ItemProperty> current_attributes;
    std::pair<int, int> written_skipped;
    app.modder().mem().run_while_suspended([&] {
      app.modder().require_item_target(target);
      before_copy_basic = app.modder().read_basic_fields(ib);
      before_copy_attributes = app.modder().read_attributes(ib);
      if (withIdent) {
        BasicState identity_fields;
        if (!app.item().last_name.empty()) {
          identity_fields.strs["道具名字"] = app.item().last_name;
        }
        if (!app.item().last_alias.empty()) {
          identity_fields.strs["道具别名"] = app.item().last_alias;
        }
        if (app.item().last_type >= 0) {
          identity_fields.ints["类型"] = app.item().last_type;
        }
        app.modder().write_basic_fields(ib, identity_fields);
      }
      written_skipped = app.modder().write_attributes(ib, app.item().last_attrs);
      current_basic = app.modder().read_basic_fields(ib);
      current_attributes = app.modder().read_attributes(ib);
    });
    if (!keep_read_snapshot) {
      app.item().current_basic = std::move(before_copy_basic);
      app.item().current_attrs = std::move(before_copy_attributes);
      app.item().has_current_snapshot = true;
      app.item().current_snapshot_target = target;
    }
    ++app.item().edit_revision;
    app.item().attrs = current_attributes;
    // Copied rows belong to the cached item, not to this target's read snapshot.
    app.item().attr_source_indices.assign(current_attributes.size(), std::nullopt);
    int written = written_skipped.first;
    int skipped = written_skipped.second;
    std::string msg =
        std::string(withIdent ? "已复制上一件物品的属性+名字/别名/类型,写入 "
                              : "已复制上一件物品的属性(名字/别名/类型保持原样),写入 ") +
        std::to_string(written) + " 条。";
    if (ib == app.item().last_item_base) {
      msg += "(注意:当前物品就是缓存的那件)";
    }
    if (skipped > 0) {
      msg += "(" + std::to_string(skipped) + " 条因节点池无空闲槽被跳过,可点\"重置节点池\"后重试)";
    }
    msg += keep_read_snapshot ? "当前属性值保留原读取快照。"
                              : "已自动读取新目标写入前快照,作为当前属性值。";
    msg += "已回读内存,游戏效果待刷新,请把物品扔到地上再捡起。";
    // 表格同步为已写入的内容,与内存一致
    app.item().loaded_target = target;
    fill_basic(app, current_basic);
    app.item().attr_sel.assign(app.item().attrs.size(), false);
    app.set_status(msg);
  } catch (const std::exception& ex) {
    std::string msg = sanitize(ex.what(), !app.hidden);
    app.set_status("复制失败:" + msg);
  }
}

void on_load_tpl(App& app) {
  std::string path =
      open_file_dialog(app_dir_w(), L"JSON 文件 (*.json)\0*.json\0所有文件 (*)\0*.*\0\0");
  if (path.empty()) return;
  TemplateLoadResult res;
  try {
    res = JsonTemplate::load(path, app.cfg().basic_fields);
  } catch (const std::exception& ex) {
    msg_box("加载失败", "加载 JSON 失败,什么都不做:\n" + sanitize(ex.what(), !app.hidden),
            MB_ICONERROR);
    return;
  }
  // 名字/别名/类型: 模板里有就先问要不要一起导入, 再动手(取消 = 什么都不做)
  std::string nm, al, ty;
  {
    auto n1 = res.basic_strings.find("道具名字");
    if (n1 != res.basic_strings.end()) nm = n1->second;
    auto a1 = res.basic_strings.find("道具别名");
    if (a1 != res.basic_strings.end()) al = a1->second;
    auto t1 = res.basic_values.find("类型");
    if (t1 != res.basic_values.end()) ty = field_value_display(app, "类型", t1->second);
  }
  if (nm.empty() && al.empty() && ty.empty()) {
    apply_loaded_tpl(app, res, true);  // 没有这三项, 直接全量导入
    return;
  }
  std::string q = "模板里带有:";
  if (!nm.empty()) q += "\n  道具名字: " + nm;
  if (!al.empty()) q += "\n  道具别名: " + al;
  if (!ty.empty()) q += "\n  类型: " + ty;
  ask_include_ident(app, "导入模板", q, "这三项(名字/别名/类型)要不要一起导入？词条一定导入。",
                    "已取消导入(什么都没改)。",
                    [&app, res](bool with_ident) { apply_loaded_tpl(app, res, with_ident); });
}

// 真正应用模板: withIdent=false 时不导入 类型 与 名字/别名, 其余照常。
static void apply_loaded_tpl(App& app, const TemplateLoadResult& res, bool withIdent) {
  for (size_t i = 0; i < app.cfg().basic_fields.size(); ++i) {
    const auto& f = app.cfg().basic_fields[i];
    if (f.readonly) continue;
    auto it = res.basic_values.find(f.label);
    if (it == res.basic_values.end()) continue;
    if (!withIdent && f.label == "类型") continue;  // 类型归入"名字/别名"一档
    AppItemState::BasicWidget& w = app.item().basic[i];
    if (f.type == "string_ptr") {
      std::snprintf(w.strbuf, sizeof(w.strbuf), "%d", it->second);
    } else if (w.is_enum) {
      w.enum_val = it->second;
    } else {
      w.intval = it->second;
    }
  }
  ++app.item().edit_revision;
  app.item().attrs = res.attrs;
  // Templates have no physical-node provenance, even when replacing existing rows.
  for (auto& attribute : app.item().attrs) {
    attribute.node_addr = 0;
  }
  app.item().attr_sel.assign(app.item().attrs.size(), false);
  app.item().attr_source_indices.assign(app.item().attrs.size(), std::nullopt);
  if (withIdent) {
    auto n1 = res.basic_strings.find("道具名字");
    auto a1 = res.basic_strings.find("道具别名");
    for (size_t i = 0; i < app.cfg().basic_fields.size() && i < app.item().basic.size(); ++i) {
      if (app.cfg().basic_fields[i].readonly) continue;
      const std::string& lb = app.cfg().basic_fields[i].label;
      if (n1 != res.basic_strings.end() && lb == "道具名字")
        std::snprintf(app.item().basic[i].strbuf, sizeof(app.item().basic[i].strbuf), "%s",
                      n1->second.c_str());
      else if (a1 != res.basic_strings.end() && lb == "道具别名")
        std::snprintf(app.item().basic[i].strbuf, sizeof(app.item().basic[i].strbuf), "%s",
                      a1->second.c_str());
    }
  }
  if (!res.errors.empty()) {
    std::string msg = "部分属性存在错误,跳过加载相关词条,请检查原始json\n\n";
    for (const auto& e : res.errors) msg += e + "\n";
    msg_box("部分属性存在错误", msg, MB_ICONWARNING);
  }
  app.set_status(std::string("已从模板载入:") +
                 (withIdent ? "含名字/别名/类型," : "名字/别名/类型未导入,") + "基础属性 " +
                 std::to_string(res.basic_values.size()) + " 项,属性 " +
                 std::to_string(res.attrs.size()) + " 条。");
}

void on_save_as(App& app) {
  std::string path = save_file_dialog(app_dir_w(), L"JSON 文件 (*.json)\0*.json\0\0");
  if (path.empty()) return;
  try {
    BasicState st = collect_basic_state(app);
    JsonTemplate::save(path, st, app.cfg().basic_fields, app.item().attrs);
    app.set_status("已导出到 " + path + "。");
  } catch (const std::exception& ex) {
    std::string msg = sanitize(ex.what(), !app.hidden);
    msg_box("导出失败", msg, MB_ICONERROR);
    app.set_status("导出失败:" + msg);
  }
}
}  // namespace poq
