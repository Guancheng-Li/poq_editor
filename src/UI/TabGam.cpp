// 秦殇物品修改器 (PoqEditor) —— GAM 存档 Tab 入口。
// 顶栏/创建 → GamTabToolbar.cpp；树/编辑 → GamTabTree.cpp / GamTabEdit.cpp；命令 →
// GamTabLogic.cpp。

#include <windows.h>

#include <cstdio>
#include <string>

#include "imgui.h"

#include "UI/ApiGam.h"
#include "UI/App.h"
#include "UI/AppGamState.h"
#include "UI/GamTabUi.h"

namespace poq {

void render_gam_tab(App& app) {
  app.ensure_gam_data_loaded();
  render_gam_command_bar(app);
  ImGui::Separator();
  render_gam_create_row(app);
  ImGui::Separator();

  if (!app.gam().gam_loaded) {
    ImGui::TextDisabled("尚未打开 gam。点\"打开gam\"选择存档(默认定位到游戏目录)。");
    return;
  }

  float avail = ImGui::GetContentRegionAvail().x;
  float w = avail * 0.42f;
  if (w < 260.0f) w = 260.0f;
  ImGui::BeginChild("gamleft", ImVec2(w, ImGui::GetContentRegionAvail().y),
                    ImGuiChildFlags_Borders);
  render_gam_tree(app);
  ImGui::EndChild();
  ImGui::SameLine();
  ImGui::BeginChild("gamright", ImVec2(-FLT_MIN, ImGui::GetContentRegionAvail().y),
                    ImGuiChildFlags_Borders);
  render_gam_edit(app);
  ImGui::EndChild();
}

}  // namespace poq
