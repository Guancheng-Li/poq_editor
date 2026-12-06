// 主窗口 —— 顶部进程栏与已识别的游戏版本。

#include <string>
#include <vector>

#include "imgui.h"

#include "Core/GameModder.h"
#include "UI/ApiChar.h"
#include "UI/App.h"
#include "UI/AppCfgState.h"
#include "UI/AppProcessState.h"

namespace poq {

void render_top_bar(App& app) {
  const ImGuiStyle& style = ImGui::GetStyle();
  const float spacing = style.ItemSpacing.x;
  const float frame_pad_x = style.FramePadding.x * 2.0f;

  // 右侧按钮组总宽(刷新进程 + 初始化 + 帮助,用于让下拉框占满剩余宽度并右对齐)
  const char* kRefresh = "刷新进程";
  const char* kInit = "初始化";
  const char* kHelp = "帮助";
  const float refresh_w = ImGui::CalcTextSize(kRefresh).x + frame_pad_x;
  const float init_w = ImGui::CalcTextSize(kInit).x + frame_pad_x;
  const float help_w = ImGui::CalcTextSize(kHelp).x + frame_pad_x;
  const float buttons_w = refresh_w + init_w + help_w + spacing * 2.0f;

  // 进程下拉(POQ.EXE)
  std::vector<std::string> proc_labels;
  for (const auto& p : app.proc().processes) proc_labels.push_back(p.display());
  std::vector<const char*> proc_items;
  for (const auto& s : proc_labels) proc_items.push_back(s.c_str());

  // 版本显示为普通文字;进程下拉占满剩余;按钮贴右缘
  const char* kVerLabel = "游戏版本:";
  const char* kProcLabel = "选择进程:";
  const float ver_label_w = ImGui::CalcTextSize(kVerLabel).x;
  const float proc_label_w = ImGui::CalcTextSize(kProcLabel).x;
  const auto selected_pid = try_get_selected_pid(app);
  const bool connected_to_selection = selected_pid.has_value() &&
                                      app.modder().mem().is_process_alive() &&
                                      app.modder().pid() == *selected_pid;
  const char* version_text = "未初始化";
  if (connected_to_selection && app.cfg().cfg.current_mode == "mode0") {
    version_text = "v1.30版";
  } else if (connected_to_selection && app.cfg().cfg.current_mode == "mode1") {
    version_text = "steam版";
  }
  const float version_width = ImGui::CalcTextSize(version_text).x;
  const float row_w = ImGui::GetContentRegionAvail().x;
  float proc_w = row_w - ver_label_w - version_width - proc_label_w - buttons_w - spacing * 4.0f;
  if (proc_w < 80.0f) proc_w = 80.0f;  // 窗口过窄时给进程下拉保底

  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(kVerLabel);
  ImGui::SameLine(0, spacing);
  ImGui::TextUnformatted(version_text);
  ImGui::SameLine(0, spacing);
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(kProcLabel);
  ImGui::SameLine(0, spacing);
  ImGui::SetNextItemWidth(proc_w);
  int sel = app.proc().proc_selected;
  if (ImGui::Combo("##proc", &sel, proc_items.data(), static_cast<int>(proc_items.size()))) {
    app.proc().proc_selected = sel;
  }
  ImGui::SameLine(0, spacing);
  if (ImGui::Button("刷新进程")) app.refresh_processes();
  ImGui::SameLine(0, spacing);
  if (ImGui::Button("初始化")) on_init(app);
  ImGui::SameLine(0, spacing);
  if (ImGui::Button("帮助")) {
    // 弹窗打开瞬间跳到当前所在 tab 的说明(仅第一帧生效,之后可自由切换)
    app.help_tab = app.cur_tab;
    app.help_jump = true;
    ImGui::OpenPopup("帮助");
  }
}
}  // namespace poq
