// GAM tab —— 右侧物品/词条编辑 UI。

#include "UI/UiTabCommon.h"

namespace poq {
// 词条表装载: 直接拿物品末尾的 44 字节节点链(G_Info 只是它的文本渲染, 不参与编辑)。
// 同 ID 的多个节点各自成行, 保持原次序与系数, 不合并成一行。
static void gam_load_nodes(App& app, poq::GamItem& it) {
  app.gam().gam_nodes = it.affixes;
  app.gam().gam_grow_sel.assign(app.gam().gam_nodes.size(), 0);
  app.gam().gam_nodes_dirty = false;
  app.gam().gam_gtext_seen = it.get_g_info();  // 仅用于保存后核对内容未被改写
}

void render_gam_edit(App& app) {
  if (gam_sel_mode(app) != 1) {
    ImGui::TextDisabled("左侧选中地图后，点选一件物品进入编辑。");
    return;
  }
  poq::GamItem& it = app.gam().gam_file.items[static_cast<size_t>(app.gam().gam_sel_item)];
  // 非装备记录(技能等): 词条 id 不在装备属性表里, 编辑会破坏它 -> 直接不给改
  if (gam_is_non_equipment(it)) {
    ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f),
                       "这是非装备记录（技能等），属性编辑已禁用。");
    ImGui::TextWrapped(
        "它的词条用的是另一套属性 id（0x10x/0x11x，如 驯兽最大数量 / "
        "召唤伙伴个数），不在装备属性表内。"
        "编辑器无法安全改写它的词条数组，所以这里只读；需要删除的话在左侧树上用\"删除\"。");
    if (app.gam().gam_loaded) {
      ImGui::Separator();
      ImGui::Text("记录: %s  长度 %d  词条节点 %d", it.alias.c_str(),
                  static_cast<int>(it.content.size()), static_cast<int>(it.affixes.size()));
      for (const auto& a : it.affixes)
        ImGui::BulletText("id 0x%03X  值 %g  颜色 %u  激活 %u", static_cast<unsigned>(a.id),
                          a.value, a.color, a.active);
    }
    return;
  }
  // 选中物品变化: 先提交上一件的词条编辑, 再载入新物品
  if (app.gam().gam_edit_loaded_item != app.gam().gam_sel_item) {
    if (app.gam().gam_edit_loaded_item >= 0 &&
        app.gam().gam_edit_loaded_item < static_cast<int>(app.gam().gam_file.items.size()))
      gam_commit_nodes(
          app, app.gam().gam_file.items[static_cast<size_t>(app.gam().gam_edit_loaded_item)]);
    gam_load_nodes(app, it);
    std::snprintf(app.gam().gam_alias_buf, sizeof(app.gam().gam_alias_buf), "%s", it.alias.c_str());
    std::snprintf(app.gam().gam_name_buf, sizeof(app.gam().gam_name_buf), "%s",
                  poq::gbk_to_utf8(it.name).c_str());
    app.gam().gam_edit_loaded_item = app.gam().gam_sel_item;
  }
  // 名称(标签放输入框左边)
  ImGui::Text("记录长度 %u 字节%s", it.len, it.is_new ? "   （新增，保存后写入所选地图）" : "");
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("道具名字");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(240.0f);
  if (ImGui::InputText("##gamname", app.gam().gam_name_buf, sizeof(app.gam().gam_name_buf))) {
    if (!it.set_name(poq::utf8_to_gbk(app.gam().gam_name_buf)))  // 非法则还原
      std::snprintf(app.gam().gam_name_buf, sizeof(app.gam().gam_name_buf), "%s",
                    poq::gbk_to_utf8(it.name).c_str());
    else
      app.gam().gam_filter_dirty = true;
  }
  ImGui::SameLine();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("道具别名");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(220.0f);
  if (ImGui::InputText("##gamalias", app.gam().gam_alias_buf, sizeof(app.gam().gam_alias_buf),
                       ImGuiInputTextFlags_CharsNoBlank)) {
    if (!it.set_alias(app.gam().gam_alias_buf))  // 非法则还原
      std::snprintf(app.gam().gam_alias_buf, sizeof(app.gam().gam_alias_buf), "%s",
                    it.alias.c_str());
    else
      app.gam().gam_filter_dirty = true;
  }
  ImGui::Separator();
  // 基础字段网格(3 列)
  const float avail = ImGui::GetContentRegionAvail().x;
  const int cols = avail >= 800.0f ? 4 : (avail >= 500.0f ? 3 : 2);
  if (ImGui::BeginTable("gambasic", cols, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
    const auto& bfs = app.cfg().cfg.current().basic_fields;
    auto findCfg = [&](const char* label) -> const poq::BasicFieldCfg* {
      for (const auto& bf : bfs)
        if (bf.label == label) return &bf;
      return nullptr;
    };
    for (const auto& f : poq::GamFile::field_list()) {
      ImGui::TableNextColumn();
      ImGui::TextUnformatted(f.label);
      bool ok = false;
      int32_t v = it.get_field(f.name, &ok);
      int ed = ok ? static_cast<int>(v) : -1;
      const char* lbl = gam_field_to_item_label(f.name);
      const poq::BasicFieldCfg* bf = lbl ? findCfg(lbl) : nullptr;
      std::string id = "##gam" + std::string(f.name);
      ImGui::SetNextItemWidth(-FLT_MIN);
      if (bf && !bf->enum_map.empty()) {
        const size_t bf_idx = static_cast<size_t>(bf - bfs.data());
        auto& options = app.cfg().gam_enum_options[bf_idx];
        int cur = options.index_of(ed);
        if (ImGui::Combo(id.c_str(), &cur, EnumComboOptions::label_at, &options,
                         static_cast<int>(options.labels.size()))) {
          if (cur >= 0) it.set_field(f.name, options.values[static_cast<size_t>(cur)]);
        }
      } else if (ImGui::InputInt(id.c_str(), &ed)) {
        if (bf) ed = bf->clamp(ed);  // 合法校验与"道具修改"一致
        it.set_field(f.name, ed);
      }
    }
    ImGui::EndTable();
  }
  ImGui::Separator();
  // 词条表的数据源是物品末尾的数值节点, 不是 G_Info 文本:
  // 同 ID 的多个节点各占一行(不合并), 顺序、颜色、激活、系数都按原节点显示。
  ImGui::TextUnformatted("词条（一行一个数值节点，同 ID 不合并）：");
  // 颜色 + 激活的六项文案与转换集中在 UiAffixColor(与内存/USE 道具页同源)。
  // 属性名下拉: 直接按节点 id 查 ItemData 表(显示 "29：普通攻击")。
  const std::vector<uint32_t>& attr_ids = []() -> const std::vector<uint32_t>& {
    static const std::vector<uint32_t> ids = [] {
      std::vector<uint32_t> values;
      for (const auto& kv : ItemData::attr_names()) values.push_back(kv.first);
      return values;
    }();
    return ids;
  }();
  const std::vector<const char*>& attr_labels = []() -> const std::vector<const char*>& {
    static const std::vector<std::string> storage = [] {
      std::vector<std::string> values;
      for (const auto& kv : ItemData::attr_names())
        values.push_back(ItemData::attr_display(kv.first));
      return values;
    }();
    static const std::vector<const char*> labels = [] {
      std::vector<const char*> values;
      for (const std::string& text : storage) values.push_back(text.c_str());
      return values;
    }();
    return labels;
  }();
  static const std::vector<std::string>& pct_list = ItemData::percent_display_list_ref();
  static std::vector<const char*> pct_c;
  if (pct_c.empty())
    for (auto& t : pct_list) pct_c.push_back(t.c_str());
  if (ImGui::BeginTable("grows", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
    // 列顺序与"道具修改"一致: 选择 / 属性名 / 属性颜色 / 类型 / 属性值
    ImGui::TableSetupColumn("选择", ImGuiTableColumnFlags_WidthFixed, 40.0f);
    ImGui::TableSetupColumn("属性名", ImGuiTableColumnFlags_WidthFixed, 180.0f);
    ImGui::TableSetupColumn("属性颜色", ImGuiTableColumnFlags_WidthFixed, 150.0f);
    ImGui::TableSetupColumn("类型", ImGuiTableColumnFlags_WidthFixed, 80.0f);
    ImGui::TableSetupColumn("属性值", ImGuiTableColumnFlags_WidthStretch, 0.0f);
    ImGui::TableHeadersRow();
    for (int i = 0; i < static_cast<int>(app.gam().gam_nodes.size()); ++i) {
      auto& node = app.gam().gam_nodes[static_cast<size_t>(i)];
      ImGui::PushID(i);
      ImGui::TableNextRow();
      if (ImGui::TableSetColumnIndex(0)) {
        bool selected = (i < static_cast<int>(app.gam().gam_grow_sel.size())) &&
                        app.gam().gam_grow_sel[static_cast<size_t>(i)];
        if (ImGui::Checkbox("##sel", &selected) &&
            i < static_cast<int>(app.gam().gam_grow_sel.size())) {
          app.gam().gam_grow_sel[static_cast<size_t>(i)] = selected ? 1 : 0;
        }
      }
      if (ImGui::TableSetColumnIndex(1)) {
        int current = -1;
        for (size_t k = 0; k < attr_ids.size(); ++k) {
          if (attr_ids[k] == static_cast<uint32_t>(node.id)) {
            current = static_cast<int>(k);
            break;
          }
        }
        std::vector<const char*> with_custom;
        std::string custom_text;
        int custom_base = 0;
        if (current < 0) {
          // 表里没有这个 id: 按原始十六进制 ID 置顶显示, 保存时原样保留。
          custom_text = ItemData::attr_display(static_cast<uint32_t>(node.id));
          with_custom.reserve(attr_labels.size() + 1);
          with_custom.push_back(custom_text.c_str());
          with_custom.insert(with_custom.end(), attr_labels.begin(), attr_labels.end());
          custom_base = 1;
          current = 0;
        }
        ImGui::SetNextItemWidth(-FLT_MIN);
        const auto& choices = custom_base ? with_custom : attr_labels;
        if (ImGui::Combo("##nm", &current, choices.data(), static_cast<int>(choices.size()))) {
          const int picked = current - custom_base;
          if (picked >= 0 && picked < static_cast<int>(attr_ids.size()))
            node.id = static_cast<int32_t>(attr_ids[static_cast<size_t>(picked)]);
          app.gam().gam_nodes_dirty = true;
        }
      }
      if (ImGui::TableSetColumnIndex(2)) {
        int current = AffixColor::index_of(node.color, node.active);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::Combo("##col", &current, AffixColor::labels(), AffixColor::label_count())) {
          AffixColor::value_of(current, &node.color, &node.active);
          app.gam().gam_nodes_dirty = true;
        }
      }
      if (ImGui::TableSetColumnIndex(3)) {
        // "类型"= 节点系数 a(0 数值 / 1 百分比), 语义与内存道具页一致。
        int current = node.a != 0.0f ? 1 : 0;
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::Combo("##pct", &current, pct_c.data(), static_cast<int>(pct_c.size()))) {
          node.a = (current == 1) ? 1.0f : 0.0f;
          app.gam().gam_nodes_dirty = true;
        }
      }
      if (ImGui::TableSetColumnIndex(4)) {
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::InputFloat("##v", &node.value, 1.0f, 100.0f, "%.6g")) {
          app.gam().gam_nodes_dirty = true;
        }
      }
      ImGui::PopID();
    }
    ImGui::EndTable();
  }
  // 添加: 在节点链尾部追加一条(默认取第一个属性、白色、数值 0)。
  if (ImGui::Button("添加属性")) {
    poq::GamItem::AffixNode node;
    node.id = attr_ids.empty() ? 0 : static_cast<int32_t>(attr_ids[0]);
    node.active = 1;
    node.color = 0;
    node.a = 0.0f;
    node.value = 0.0f;
    node.c = 0.0f;
    app.gam().gam_nodes.push_back(node);
    app.gam().gam_grow_sel.push_back(0);
    app.gam().gam_nodes_dirty = true;
  }
  ImGui::SameLine();
  if (ImGui::Button("删除选中")) {
    for (int i = static_cast<int>(app.gam().gam_nodes.size()) - 1; i >= 0; --i) {
      if (i >= static_cast<int>(app.gam().gam_grow_sel.size()) ||
          !app.gam().gam_grow_sel[static_cast<size_t>(i)])
        continue;
      app.gam().gam_nodes.erase(app.gam().gam_nodes.begin() + i);
      app.gam().gam_grow_sel.erase(app.gam().gam_grow_sel.begin() + i);
      app.gam().gam_nodes_dirty = true;
    }
  }
  ImGui::SameLine();
  if (ImGui::Button("清空")) {
    app.gam().gam_nodes.clear();
    app.gam().gam_grow_sel.clear();
    app.gam().gam_nodes_dirty = true;
  }
  ImGui::NewLine();  // 提示另起一行
  ImGui::TextDisabled(
      "改完后点\"保存文件\"写回。只改数值/颜色/系数时直接在原节点上改写，"
      "物品的 G_Info 文本与记录长度不变；增删节点才会重排记录长度。");
}

}  // namespace poq
