// GmCmd —— 公开 API(版本表 / activate / send / capture / fix_wizard)。
#include "Core/GmCmd.h"

#include <stdexcept>

#include "Core/GmCmdInternal.h"

namespace poq::gm_cmd {

using detail::dispatch_direct;
using detail::DispatchResult;
using detail::fix_wizard_lst;
using detail::get_level;
using detail::read_rights;
using detail::send_command;
using detail::silent_prepare;

const GmVersion& steam_version() {
  static const GmVersion v{"EasyRPG.dll", 0x478D38, 0x478D34, 0x4797FC, 0x3B5334, 0xEC,
                           0x5409F8,      0x5491B8, 0x6AF60,  0x566B0,  0x28,     true};
  return v;
}

const GmVersion& v130_version() {
  static const GmVersion v{"EasyRPG116.dll", 0x3B45D0, 0x3B45CC, 0x37459C, 0x2F773C, 0x1C4, 0, 0,
                           0x6530,           0x3CDC0,  0x28,     false};
  return v;
}

CommandTarget capture_command_target(Ctx& ctx) {
  const std::lock_guard<std::recursive_mutex> lock(detail::command_mutex());
  detail::refresh_context(ctx);
  return {ctx.pid, ctx.mem.process_creation_time(), ctx.rpg, ctx.ver->mod};
}

bool is_gm_ready(Ctx& ctx) {
  const std::lock_guard<std::recursive_mutex> lock(detail::command_mutex());
  try {
    detail::refresh_context(ctx);
  } catch (...) {
    return false;
  }
  uint32_t lv = get_level(ctx);
  uint32_t rights = read_rights(ctx);
  return lv >= 5 && rights >= 8;
}

std::string activate(Ctx& ctx, Method method) {
  const std::lock_guard<std::recursive_mutex> lock(detail::command_mutex());
  detail::refresh_context(ctx);
  std::string log;
  if (method == Method::R9) {
    // 方案B:R9 注入 = Dispatch('r','9');顺带维护 wizard.lst(对齐 python
    // _do_activate:先 fix_wizard_lst(verbose),再 activate_gm_by_cmd)。
    fix_wizard_lst(ctx, true, log);
    DispatchResult res = dispatch_direct(ctx, "r", "9", 3000, false);
    detail::require_dispatch_success(res);
  } else {
    // 方案A:内存直写权限字段 + 静默建立 wizard.lst(对齐 cmd_enable)
    detail::write_permissions(ctx, 9);
    log += "[enable] 等级=" + std::to_string(get_level(ctx)) +
           " rights=" + std::to_string(read_rights(ctx)) + " OK\n";
    fix_wizard_lst(ctx, true, log);
  }
  return log;
}

std::string disable(Ctx& ctx) {
  const std::lock_guard<std::recursive_mutex> lock(detail::command_mutex());
  detail::refresh_context(ctx);
  detail::write_permissions(ctx, 1);
  return "[disable] 已还原: 等级=1 rights=1";
}

std::string send(Ctx& ctx, const std::string& text) {
  const std::lock_guard<std::recursive_mutex> lock(detail::command_mutex());
  if (text.empty()) {
    throw std::runtime_error("命令为空");
  }
  silent_prepare(ctx);
  std::string token = text;
  std::string rest;
  size_t sp = text.find(' ');
  if (sp != std::string::npos) {
    token = text.substr(0, sp);
    rest = text.substr(sp + 1);
  }
  std::string log = "[send] 直调 '" + token + "' '" + rest + "'... (版本 " +
                    (ctx.ver->is_steam ? "steam" : "130") + ")\n";
  DispatchResult res = send_command(ctx, token, rest);
  detail::require_dispatch_success(res);
  log += "=> 返回 " + std::to_string(res.value) + " (" + ((res.value != 0) ? "成功" : "失败/被拒") +
         ")\n";
  return log;
}

CaptureResult capture_detailed(Ctx& ctx, const char* kind) {
  const std::lock_guard<std::recursive_mutex> lock(detail::command_mutex());
  const std::string command = (kind != nullptr) ? kind : "";
  if (command != "look" && command != "dir" && command != "objlist") {
    throw std::runtime_error("Unsupported GM capture command");
  }
  silent_prepare(ctx);
  return detail::capture_fresh_output(ctx, command);
}

std::string capture(Ctx& ctx, const char* kind) {
  CaptureResult result = capture_detailed(ctx, kind);
  if (result.status != CaptureStatus::Complete) {
    throw std::runtime_error(result.diagnostic);
  }
  return result.text;
}

std::string fix_wizard(Ctx& ctx) {
  const std::lock_guard<std::recursive_mutex> lock(detail::command_mutex());
  detail::refresh_context(ctx);
  std::string log;
  int r = fix_wizard_lst(ctx, true, log);
  if (r == 1) return "已写入/已把权限改为 9 (重启游戏后生效)\n" + log;
  if (r == 0) return "已含 '9 <昵称>', 无需改动\n" + log;
  return "未修改 (见上方原因)\n" + log;
}
}  // namespace poq::gm_cmd
