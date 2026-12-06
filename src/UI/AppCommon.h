#pragma once
// 秦殇物品修改器 —— UI 共享类型(App 之外的通用小类型与全局)。
// 从 App.h 拆出(阶段二 §4): 让只需要"App 状态"的文件不必拉起整个 App.h。

#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "UI/UiText.h"  // MessageBoxMsg

namespace poq {
// 定义在 UiText.cpp。
extern std::vector<MessageBoxMsg> g_msgbox_queue;

// 角色字段控件状态(当前选中角色一份;切换角色时从内存重填)。
struct CharWidget {
  int intval = 0;          // dword/word/enum
  int pair_lo = 0;         // pair 下限
  int pair_hi = 0;         // pair 上限
  char strbuf[128] = {0};  // string_ptr(UTF-8,足够 50 个汉字)
  bool loaded = false;     // 读取成功过; false = 该字段读失败, 禁止保存(否则误写 0)
  bool dirty = false;      // 用户改动过(为将来 dirty-save 预留)
};

// 枚举下拉项只在配置变化时生成; Combo 的 getter 直接读取缓存字符串。
struct EnumComboOptions {
  std::vector<int> values;
  std::vector<std::string> labels;

  void build(const std::map<int, std::string>& names, bool show_value) {
    values.clear();
    labels.clear();
    values.reserve(names.size());
    labels.reserve(names.size());
    for (const auto& kv : names) {
      values.push_back(kv.first);
      labels.push_back(show_value ? std::to_string(kv.first) + "：" + kv.second : kv.second);
    }
  }

  static const char* label_at(void* data, int idx) {
    const auto& options = *static_cast<const EnumComboOptions*>(data);
    if (idx < 0 || static_cast<size_t>(idx) >= options.labels.size()) return nullptr;
    return options.labels[static_cast<size_t>(idx)].c_str();
  }

  int index_of(int value) const {
    for (size_t i = 0; i < values.size(); ++i)
      if (values[i] == value) return static_cast<int>(i);
    return -1;
  }
};

}  // namespace poq
