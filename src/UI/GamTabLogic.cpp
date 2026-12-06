// GAM 存档 tab —— 打开/保存/剪贴板/无中生有(计划 P3 自 TabGam.cpp 拆出)。

#include "UI/GamTabLogic.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "Core/FileBackup.h"
#include "Core/GamFile.h"
#include "Core/ItemData.h"
#include "Core/JsonTemplate.h"
#include "Core/TextCodec.h"
#include "UI/ApiChar.h"
#include "UI/App.h"
#include "UI/AppGamState.h"
#include "UI/GamItemSelection.h"
#include "UI/UiBackupClose.h"

namespace poq {

static void apply_gam_paste_attr(App& app, int idx, bool withIdent);

// 道具修改属性名(UTF-8) -> 该属性在 G_Info 里的词条名(UTF-8)。差异:
// "普通攻击"↔"普通攻击力"; "X属性攻击"↔"X系攻击力"; "普通防御"↔"普通防御力";
// "X属性防御"↔"X系防御力"。
std::string attr_g_info_alias_u8(const std::string& n) {
  return poq::ItemData::attr_g_info_name(n);  // 唯一映射表在 ItemData(GAM 写盘也用它)
}

// "29：普通攻击"(attr_display 带 id 前缀+全角冒号) -> 纯名 "普通攻击"
std::string attr_bare_name_u8(const std::string& disp) {
  size_t p = disp.find("：");  // 全角冒号(UTF-8 3B)
  if (p == std::string::npos) return disp;
  return disp.substr(p + 3);
}

// GAM 字段名 -> "道具修改"字段标签(借其类型/枚举/范围做下拉与合法校验)
const char* gam_field_to_item_label(const std::string& name) {
  static const std::map<std::string, const char*> m = {
      {"lvl", "等级"},         {"dur", "耐久度"},       {"durmax", "耐久度上限"},
      {"price", "基准价格"},   {"wgt", "重量"},         {"type", "类型"},
      {"ident", "是否鉴定"},   {"sockets", "孔数"},     {"req_lvl", "等级需求"},
      {"req_str", "力量需求"}, {"req_agi", "敏捷需求"}, {"req_con", "体质需求"},
      {"wx", "五行"},          {"arrows", "弓箭数量"},
  };
  auto it = m.find(name);
  return it == m.end() ? nullptr : it->second;
}

// 物品显示名: 中文名(别名), 没有中文映射时仅别名。
std::string gam_item_disp_name(const App& app, const std::string& alias) {
  if (app.gam().gam_item_names_loaded) {
    std::string cn = app.gam().gam_item_names.cn(alias);
    if (!cn.empty()) return cn + "(" + alias + ")";
  }
  return alias;
}

// 生成物品属性提示(悬停显示): 解析记录 -> 固定字段 + 词条文本。
std::string gam_format_item_tip(const App& app, const std::vector<uint8_t>& rec) {
  poq::GamItem it;
  if (!poq::GamItem::parse_record(rec, it)) return "";
  std::string out = gam_item_disp_name(app, it.alias);
  bool ok = false;
  int32_t lvl = it.get_field("lvl", &ok);
  if (ok) out += "  Lv" + std::to_string(static_cast<int>(lvl));
  out += "\n";
  // 关键字段: 价格/重量/类型/鉴定/孔数/五行/需求/攻防
  auto addf = [&](const char* label, const char* name) {
    bool o = false;
    int32_t v = it.get_field(name, &o);
    if (o && v != -1) out += std::string(label) + std::to_string(static_cast<int>(v)) + " ";
  };
  addf("价格", "price");
  addf("重量", "wgt");
  addf("类型", "type");
  addf("鉴定", "ident");
  addf("孔数", "sockets");
  addf("五行", "wx");
  addf("需等级", "req_lvl");
  addf("需力量", "req_str");
  addf("需敏捷", "req_agi");
  addf("需体质", "req_con");
  addf("攻击", "f_118");
  addf("防御", "f_11c");
  out += "\n词条:\n" + poq::gbk_to_utf8(it.get_g_info());
  return out;
}

void gam_on_open(App& app) {
  std::string sel = open_game_file_dialog(app, GameDirectory::Gam,
                                          L"GAM 存档 (*.gam)\0*.gam\0所有文件 (*)\0*.*\0\0");
  if (sel.empty()) return;
  poq::GamFile gf;
  std::string err;
  if (!poq::GamFile::load(sel, gf, err)) {
    msg_box("打开失败", err, MB_ICONERROR);
    return;
  }
  // 打开时自动备份原文件: 统一命名 <原文件名含后缀>.<YYYYMMDDHHMMSS>.bak
  {
    std::wstring w = utf8_to_wide(sel);
    std::wstring bak;
    if (poq::FileBackup::create_backup(w, &bak)) track_backup(w, bak);
  }
  app.gam().gam_file = std::move(gf);
  app.gam().gam_regions_items = -1;
  app.gam().gam_filter_dirty = true;
  app.gam().gam_live_counts_dirty = true;
  app.gam().gam_path = sel;
  app.gam().gam_loaded = true;
  app.gam().gam_sel_container = -1;
  app.gam().gam_sel_item = -1;
  app.gam().gam_edit_loaded_item = -1;
  app.set_status("GAM 已打开: " + app.gam().gam_path + "（容器 " +
                 std::to_string(app.gam().gam_file.containers.size()) + "，物品 " +
                 std::to_string(app.gam().gam_file.items.size()) + "）");
}

void gam_on_save(App& app) {
  AppGamState& gam = app.gam();
  if (!gam.gam_loaded) {
    msg_box("提示", "请先打开 gam 存档。", MB_ICONINFORMATION);
    return;
  }
  // 提交当前物品的节点编辑(只补丁式改写节点, 不动 G_Info)
  if (gam_sel_mode(app) == 1) {
    gam_commit_nodes(app, gam.gam_file.items[static_cast<size_t>(gam.gam_sel_item)]);
  }
  const auto selection_offset =
      remember_gam_selection(gam.gam_file, gam.gam_sel_container, gam.gam_sel_item);
  const bool had_item_selection = gam.gam_sel_item >= 0;
  // 组装待插入记录(所有 is_new 物品 -> 按其当前内容重编)
  std::vector<std::pair<int, std::vector<uint8_t>>> added;
  for (size_t item_index = 0; item_index < gam.gam_file.items.size(); ++item_index) {
    const auto& item = gam.gam_file.items[item_index];
    if (!item.is_new || item.removed) {
      continue;
    }
    for (size_t container_index = 0; container_index < gam.gam_file.containers.size();
         ++container_index) {
      const auto& item_indices = gam.gam_file.containers[container_index].item_idx;
      if (std::find(item_indices.begin(), item_indices.end(), static_cast<int>(item_index)) ==
          item_indices.end()) {
        continue;
      }
      std::vector<uint8_t> record;
      if (GamItem::build_record(item, record)) {
        added.emplace_back(static_cast<int>(container_index), std::move(record));
      }
      break;
    }
  }
  std::string err;
  if (!GamFile::save(gam.gam_file, gam.gam_path, added, err)) {
    msg_box("保存失败", err, MB_ICONERROR);
    return;
  }

  GamFile reloaded;
  const bool reload_ok = GamFile::load(gam.gam_path, reloaded, err);
  gam.gam_sel_item = restore_gam_selection(gam.gam_file, reload_ok ? &reloaded : nullptr,
                                           gam.gam_sel_container, selection_offset);
  if (reload_ok) {
    gam.gam_file = std::move(reloaded);
  }
  if (gam.gam_sel_container >= static_cast<int>(gam.gam_file.containers.size())) {
    gam.gam_sel_container = -1;
  }

  // 保存已发布新的场景。两种重载结果都需要刷新树和编辑缓冲。
  gam.gam_regions_items = -1;
  gam.gam_filter_dirty = true;
  gam.gam_live_counts_dirty = true;
  gam.gam_edit_loaded_item = -1;
  gam.gam_nodes.clear();
  gam.gam_grow_sel.clear();
  gam.gam_gtext_seen.clear();
  gam.gam_nodes_dirty = false;
  gam.gam_name_buf[0] = '\0';
  gam.gam_alias_buf[0] = '\0';

  std::string status =
      reload_ok ? "GAM 已保存：" + gam.gam_path + "（新增 " + std::to_string(added.size()) + " 件）"
                : "GAM 已写盘, 但重新打开失败: " + err;
  if (had_item_selection && gam.gam_sel_item < 0) {
    status += "（已取消物品选择）";
  }
  app.set_status(status);
}

// 非装备记录(技能等): 词条数组里含"装备属性表(0x00..0x62)之外"的 id(技能属性在 0x10x/0x11x)。
// 这类记录的词条名/id 不在下拉表里, 编辑会把它们从词条数组里丢掉 -> 禁用属性编辑。
bool gam_is_non_equipment(const poq::GamItem& it) {
  if (!it.has_affixes) return false;
  for (const auto& a : it.affixes)
    if (poq::ItemData::attr_names().find(static_cast<uint32_t>(a.id)) ==
        poq::ItemData::attr_names().end())
      return true;
  return false;
}

int gam_sel_mode(const App& app) {
  if (app.gam().gam_sel_container >= 0 && app.gam().gam_sel_item >= 0 &&
      app.gam().gam_sel_item < static_cast<int>(app.gam().gam_file.items.size()))
    return 1;  // 选中物品
  if (app.gam().gam_sel_container >= 0 &&
      app.gam().gam_sel_container < static_cast<int>(app.gam().gam_file.containers.size()))
    return 2;  // 仅选中地图
  return 0;
}

// 复制指定物品的整条记录到剪贴板。
void gam_copy_item_at(App& app, int idx) {
  if (idx < 0 || idx >= static_cast<int>(app.gam().gam_file.items.size())) return;
  const poq::GamItem& it = app.gam().gam_file.items[static_cast<size_t>(idx)];
  if (it.is_new) {
    poq::GamItem::build_record(it, app.gam().gam_clip_record);
  } else if (it.rec_end <= app.gam().gam_file.buf.size()) {
    app.gam().gam_clip_record.assign(
        app.gam().gam_file.buf.begin() + static_cast<ptrdiff_t>(it.pos),
        app.gam().gam_file.buf.begin() + static_cast<ptrdiff_t>(it.rec_end));
  }
  app.gam().gam_has_record = !app.gam().gam_clip_record.empty();
  app.set_status(app.gam().gam_has_record ? "已复制物品：" + it.alias : "复制物品失败");
}

void gam_on_copy_item(App& app) {
  if (gam_sel_mode(app) != 1) {
    msg_box("提示", "请先在左侧选中一件物品，再点\"复制物品\"。", MB_ICONINFORMATION);
    return;
  }
  gam_copy_item_at(app, app.gam().gam_sel_item);
}

// 把新建物品放到目标容器已有物品右侧(错开坐标, 避免叠位/不可见; 无已有物品则保留源坐标)
static void gam_place_new_item(App& app, int item_idx) {
  if (item_idx < 0 || item_idx >= static_cast<int>(app.gam().gam_file.items.size())) return;
  if (app.gam().gam_sel_container < 0 ||
      app.gam().gam_sel_container >= static_cast<int>(app.gam().gam_file.containers.size()))
    return;
  auto& cont = app.gam().gam_file.containers[static_cast<size_t>(app.gam().gam_sel_container)];
  long maxx = -0x7FFFFFFF;
  for (int idx : cont.item_idx) {
    if (idx < 0 || idx >= static_cast<int>(app.gam().gam_file.items.size())) continue;
    if (idx == item_idx) continue;
    bool ok = false;
    int32_t x = app.gam().gam_file.items[static_cast<size_t>(idx)].get_field("f_c8", &ok);
    if (ok && x >= 0 && x < 0x1000000) maxx = std::max<long>(maxx, static_cast<long>(x));
  }
  int newx = (maxx > -0x7FFFFFFF) ? static_cast<int>(maxx + 40) : 100;
  app.gam().gam_file.items[static_cast<size_t>(item_idx)].set_field("f_c8", newx);
}

// 把剪贴板记录作为新物品粘贴到容器 ci。
void gam_paste_into(App& app, int ci) {
  if (!app.gam().gam_has_record || app.gam().gam_clip_record.empty()) {
    msg_box("提示", "剪贴板中没有物品记录，请先\"复制物品\"或从目录\"创建物品\"。",
            MB_ICONINFORMATION);
    return;
  }
  if (ci < 0 || ci >= static_cast<int>(app.gam().gam_file.containers.size())) return;
  poq::GamItem it;
  if (!poq::GamItem::parse_record(app.gam().gam_clip_record, it)) {
    msg_box("粘贴失败", "剪贴板记录不是合法物品帧。", MB_ICONERROR);
    return;
  }
  it.is_new = true;
  auto& items = app.gam().gam_file.items;
  int idx = static_cast<int>(items.size());
  items.push_back(std::move(it));
  app.gam().gam_file.containers[static_cast<size_t>(ci)].item_idx.push_back(idx);
  app.gam().gam_sel_container = ci;
  app.gam().gam_sel_item = idx;
  app.gam().gam_edit_loaded_item = -1;
  gam_place_new_item(app, idx);  // 错开坐标避免叠位/不可见
  app.set_status("已粘贴物品：" + items[static_cast<size_t>(idx)].alias);
}

void gam_on_paste_item(App& app) {
  if (gam_sel_mode(app) < 2) {
    msg_box("提示", "请先在左侧选中一个地图(容器)。", MB_ICONINFORMATION);
    return;
  }
  gam_paste_into(app, app.gam().gam_sel_container);
}

void gam_on_copy_attr(App& app) {
  if (gam_sel_mode(app) != 1) {
    msg_box("提示", "请先选中一件物品(在右侧编辑界面)。", MB_ICONINFORMATION);
    return;
  }
  const poq::GamItem& it = app.gam().gam_file.items[static_cast<size_t>(app.gam().gam_sel_item)];
  if (gam_is_non_equipment(it)) {
    msg_box("提示", "这是非装备记录（技能等），不支持复制属性。", MB_ICONINFORMATION);
    return;
  }
  app.gam().gam_clip_fields.clear();
  for (const auto& f : poq::GamFile::field_list()) {
    bool ok = false;
    int32_t v = it.get_field(f.name, &ok);
    if (ok) app.gam().gam_clip_fields[f.name] = v;
  }
  // 词条载荷按顺序复制原始节点(含未命名 DWORD 与系数), 不再搬 G_Info 文本。
  app.gam().gam_clip_nodes = it.affixes;
  app.gam().gam_clip_name = poq::gbk_to_utf8(it.name);  // 名字(UTF-8, 供询问框显示)
  app.gam().gam_clip_alias = it.alias;
  app.gam().gam_has_attrs = true;
  app.set_status("已复制属性：" + it.alias);
}

void gam_on_paste_attr(App& app) {
  if (gam_sel_mode(app) != 1) {
    msg_box("提示", "请先选中一件物品(在右侧编辑界面)。", MB_ICONINFORMATION);
    return;
  }
  if (!app.gam().gam_has_attrs) {
    msg_box("提示", "剪贴板中没有属性，请先\"复制属性\"。", MB_ICONINFORMATION);
    return;
  }
  poq::GamItem& it = app.gam().gam_file.items[static_cast<size_t>(app.gam().gam_sel_item)];
  if (gam_is_non_equipment(it)) {
    msg_box("提示", "这是非装备记录（技能等），属性编辑已禁用，不能粘贴属性。", MB_ICONINFORMATION);
    return;
  }
  // 先问"名字/别名/类型"要不要一起粘贴, 再动手(取消 = 什么都不做)
  int idx = app.gam().gam_sel_item;
  std::string q = "来源物品:";
  if (!app.gam().gam_clip_name.empty()) q += "\n  名字: " + app.gam().gam_clip_name;
  if (!app.gam().gam_clip_alias.empty()) q += "\n  别名: " + app.gam().gam_clip_alias;
  {
    auto ft = app.gam().gam_clip_fields.find("type");
    int tv = ft != app.gam().gam_clip_fields.end() ? static_cast<int>(ft->second) : -1;
    q += "\n  类型: " + field_value_display(app, "类型", tv);  // 枚举显示"值：名字"
  }
  ask_include_ident(app, "粘贴属性", q,
                    "这三项(名字/别名/类型)要不要一起粘贴？其余属性按所选方式粘贴。",
                    "已取消粘贴属性(什么都没改)。",
                    [&app, idx](bool with_ident) { apply_gam_paste_attr(app, idx, with_ident); });
}

// 真正做粘贴: withIdent=true 连名字/别名/类型一起; false 只粘贴其余属性。
static void apply_gam_paste_attr(App& app, int idx, bool withIdent) {
  if (idx < 0 || idx >= static_cast<int>(app.gam().gam_file.items.size())) return;
  poq::GamItem& it = app.gam().gam_file.items[static_cast<size_t>(idx)];
  bool affix_ok = true;
  for (const auto& kv : app.gam().gam_clip_fields) {
    if (!withIdent && kv.first == "type") continue;  // 类型归入"名字/别名"一档
    it.set_field(kv.first.c_str(), kv.second);
  }
  // 词条按原节点逐条覆盖(同 ID 的重复节点与系数原样保留), 不调用 set_g_info。
  // 节点数相同时 patch_affixes 只改节点区; 不同才整链重编。
  if (!app.gam().gam_clip_nodes.empty()) {
    affix_ok = it.patch_affixes(app.gam().gam_clip_nodes);
    if (!affix_ok) affix_ok = it.set_affixes(app.gam().gam_clip_nodes);
  }
  if (withIdent) {
    if (!app.gam().gam_clip_name.empty()) it.set_name(poq::utf8_to_gbk(app.gam().gam_clip_name));
    if (!app.gam().gam_clip_alias.empty()) it.set_alias(app.gam().gam_clip_alias);
    app.gam().gam_filter_dirty = true;
  }
  app.gam().gam_edit_loaded_item = -1;  // 刷新界面
  std::string msg = std::string(withIdent ? "已粘贴属性+名字/别名/类型到 "
                                          : "已粘贴属性(名字/别名/类型保持原样)到 ") +
                    it.alias;
  if (!affix_ok) msg += "（该物品没有可用的词条链，词条未改动）";
  msg += "。记得点\"保存文件\"。";
  app.set_status(msg);
}

void gam_on_create(App& app) {
  if (!app.gam().gam_cat_loaded || app.gam().gam_sel_cat < 0 ||
      app.gam().gam_sel_cat >= static_cast<int>(app.gam().gam_catalog.cats.size())) {
    msg_box("提示", "内置物品目录未加载，请检查程序文件是否完整。", MB_ICONINFORMATION);
    return;
  }
  const auto& ents = app.gam().gam_catalog.items[static_cast<size_t>(app.gam().gam_sel_cat)];
  if (ents.empty() || app.gam().gam_sel_cat_item < 0 ||
      app.gam().gam_sel_cat_item >= static_cast<int>(ents.size()))
    return;
  if (gam_sel_mode(app) < 2) {
    msg_box("提示", "请先在左侧选中一个地图(容器)。", MB_ICONINFORMATION);
    return;
  }
  const auto& e = ents[static_cast<size_t>(app.gam().gam_sel_cat_item)];
  poq::GamItem it;
  if (!poq::GamItem::parse_record(e.rec, it)) {
    msg_box("创建失败", "目录记录不是合法物品帧。", MB_ICONERROR);
    return;
  }
  it.is_new = true;
  auto& items = app.gam().gam_file.items;
  int idx = static_cast<int>(items.size());
  items.push_back(std::move(it));
  app.gam()
      .gam_file.containers[static_cast<size_t>(app.gam().gam_sel_container)]
      .item_idx.push_back(idx);
  app.gam().gam_sel_item = idx;
  app.gam().gam_edit_loaded_item = -1;
  gam_place_new_item(app, idx);  // 错开坐标避免叠位/不可见
  app.set_status("已创建物品：" + gam_item_disp_name(app, e.name));
}

// 把界面上的节点编辑提交到物品。节点数不变时只补丁式改写被编辑的节点
// (G_Info 与记录长度都不动); 节点数变了才整链重编(记录会变长, 由保存流程重排)。
void gam_commit_nodes(App& app, GamItem& it) {
  if (!app.gam().gam_nodes_dirty) return;
  if (app.gam().gam_nodes == it.affixes) {  // 界面没改(或已提交过)
    app.gam().gam_nodes_dirty = false;
    return;
  }
  if (it.patch_affixes(app.gam().gam_nodes)) {
    app.gam().gam_nodes_dirty = false;
    return;
  }
  // 结构变化(增/删/清空)或没有可用词条链: 整链重编。
  // set_affixes 只动节点区与末尾长度字段, 不触碰 G_Info 文本。
  if (it.set_affixes(app.gam().gam_nodes)) app.gam().gam_nodes_dirty = false;
}

}  // namespace poq
