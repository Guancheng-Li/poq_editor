// GameModder —— 关闭 / 还原 hook(从 GameModderInject 拆出)。
#include <windows.h>

#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>

#include "Core/GameModder.h"
#include "Core/GameModderInternal.h"

namespace poq {

void GameModder::reset_state() {
  pid_ = 0;
  ++item_session_;
  hook_addr_ = 0;
  cur_item_addr_ = 0;
  capture_serial_addr_ = 0;
  alloc_base_ = 0;
  pool_base_ = 0;
  pool_size_ = 0;
  pool_published_ = false;
  orig_bytes_.clear();
}

bool GameModder::is_hook_injected(unsigned int pid) {
  const HookCfg& cfg = config_.current().hook;
  auto base = ProcessMemory::find_module_base(pid, cfg.module);
  if (!base) return false;
  try {
    if (!is_injected() || pid != pid_) {
      return false;
    }
    const auto instruction = mem_.read(*base + cfg.offset, 5);
    uint32_t relative = 0;
    std::memcpy(&relative, instruction.data() + 1, sizeof(relative));
    return instruction[0] == 0xe8 && ((*base + cfg.offset + 5 + relative) & 0xffffffffULL) ==
                                         alloc_base_ + modder_detail::kItemCaptureCodeOffset;
  } catch (...) {
    return false;
  }
}

GameModder::CloseResult GameModder::close() {
  // P0 不变量: 只要 hook 仍指向 cave, cave 就绝不能释放 —— 否则游戏执行到 hook 点
  // 会跳进已释放内存 -> 崩游戏。所以"还原 + 读回校验"必须先成功。
  CloseResult r;
  last_close_error_.clear();
  last_close_failed_ = false;
  if (mem_.is_open() && !mem_.is_process_alive()) {
    r.process_exited = true;
    reset_state();
    mem_.close();
    return r;
  }

  if (pool_base_ && pool_published_) {
    // Item chains outlive the editor and may still be traversed by the game.
    r.pool_retained = true;
    r.pool_freed = false;
    pool_base_ = 0;
    pool_size_ = 0;
    pool_published_ = false;
  }

  const bool self_injected = mem_.is_open() && hook_addr_ && !orig_bytes_.empty();
  if (self_injected) {
    // 1) 还原原始指令
    bool restored = false;
    std::string why;
    try {
      const auto restore_call = [&] {
        mem_.write_code(hook_addr_, orig_bytes_);
        restored = mem_.read(hook_addr_, static_cast<int>(orig_bytes_.size())) == orig_bytes_;
      };
      if (pid_ == ::GetCurrentProcessId()) {
        restore_call();
      } else {
        mem_.run_while_suspended(restore_call);
      }
    } catch (const std::exception& ex) {
      why = std::string("hook 还原写入失败: ") + ex.what();
    }
    // 2) 读回校验(写成功不等于落到目标进程)
    if (restored) {
      try {
        auto back = mem_.read(hook_addr_, static_cast<int>(orig_bytes_.size()));
        if (back != orig_bytes_) {
          restored = false;
          why = "hook 还原后校验不一致(目标进程仍指向 cave)";
        }
      } catch (const std::exception& ex) {
        restored = false;
        why = std::string("hook 还原校验读取失败: ") + ex.what();
      }
    }
    r.hook_restored = restored;
    if (!restored) {
      if (why.empty()) {
        why = "hook 还原后校验不一致";
      }
      // 3) 还原失败: 保留 cave 与恢复所需状态, 绝不释放
      r.cave_freed = false;
      r.error = why;
      last_close_error_ = why;
      last_close_failed_ = true;
      std::string extra;
      try {
        if (pool_base_) {
          mem_.free(pool_base_);
          r.pool_freed = true;
        }
      } catch (const std::exception& ex) {
        r.pool_freed = false;
        extra = std::string("; 节点池释放失败: ") + ex.what();
      }
      r.error += extra;
      // 清本地注入状态(地址/原始字节), 但**不**释放 cave;
      // 残留的 CALL 继续指向保留的分配, 只能提示用户重启游戏。
      reset_state();
      mem_.close();
      return r;
    }
    // 4) Keep remote wrappers alive for calls that were already inside the native setter.
    try {
      if (alloc_base_) {
        if (pid_ == ::GetCurrentProcessId()) {
          mem_.free(alloc_base_);
        } else {
          // The CALL is restored, but a previously entered setter may still return to the wrapper.
          r.cave_freed = false;
          r.cave_retained = true;
        }
      }
    } catch (const std::exception& ex) {
      r.cave_freed = false;
      r.error = std::string("cave 释放失败: ") + ex.what();
      last_close_error_ = r.error;
      last_close_failed_ = true;
    }
  }

  // 动态节点池(steam/v1.30 用, 需在句柄关闭前)
  try {
    if (pool_base_) {
      mem_.free(pool_base_);
      r.pool_freed = true;
    }
  } catch (const std::exception& ex) {
    r.pool_freed = false;
    if (!r.error.empty()) r.error += "; ";
    r.error += std::string("节点池释放失败: ") + ex.what();
    last_close_error_ = r.error;
    last_close_failed_ = true;
  }
  reset_state();
  mem_.close();
  return r;
}

void GameModder::close_no_throw() {
  close_no_throw_result();
}

GameModder::CloseResult GameModder::close_no_throw_result() {
  try {
    return close();
  } catch (const std::exception& ex) {
    CloseResult r;
    r.hook_restored = false;
    r.cave_freed = false;
    r.pool_freed = false;
    r.error = std::string("关闭时发生异常: ") + ex.what();
    last_close_error_ = r.error;
    last_close_failed_ = true;
    return r;
  } catch (...) {
    CloseResult r;
    r.hook_restored = false;
    r.cave_freed = false;
    r.pool_freed = false;
    r.error = "关闭时发生未知异常";
    last_close_error_ = r.error;
    last_close_failed_ = true;
    return r;
  }
}
}  // namespace poq
