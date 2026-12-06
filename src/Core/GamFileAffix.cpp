// GamFile —— 词条数组(记录末尾 44 字节节点链)相关实现。
//
// 从 GamFile.cpp 拆出(计划 260919 P0/P4): 游戏真正读的是记录末尾的词条数组,
// G_Info 只是它的文本渲染; 这块逻辑与 G_Info 文本处理分开, 便于单独维护。
//
#include "Core/GamFile.h"
#include "Core/SaveAffixNode.h"

namespace poq {

// ------------------------------------------------------------------
// 词条数组(记录末尾): 游戏真正读的结构, G_Info 只是它的文本渲染
// ------------------------------------------------------------------

void GamItem::parse_affixes() {
  affixes.clear();
  has_affixes = false;
  affix_tail = 0;
  const std::vector<uint8_t>& c = content;
  if (c.size() < 64) return;
  // 末尾 4 字节 = 内容长度
  if (GamFile::dw_at(c, c.size() - 4) != static_cast<uint32_t>(c.size())) return;
  // 词条数组在内容末尾: 先从尾部按 44 步长倒着验证(P4: O(节点数), 原来整段逐字节全扫);
  // 倒着不成立时退回原来的前向全扫(兼容异常布局)。
  constexpr size_t kNodeSize = save_affix::kNodeSize;
  const size_t last_node_offset = c.size() - 4 - kNodeSize;
  size_t base = 0, n = 0;
  if (save_affix::has_marker(c.data() + last_node_offset)) {
    size_t b = last_node_offset;
    size_t k = 1;
    while (b >= kNodeSize && save_affix::has_marker(c.data() + b - kNodeSize)) {
      b -= kNodeSize;
      ++k;
    }
    if (b >= 4 && GamFile::dw_at(c, b - 4) == static_cast<uint32_t>(k)) {
      base = b;
      n = k;
    }
  }
  if (n == 0) {
    // 回退: 收集所有 [0x2C][0xFFFFFFFF] 标记, 取最长 44 步长链且末节点收在长度字段之前
    std::vector<size_t> marks;
    for (size_t offset = 0; offset + save_affix::kMarkerSize <= c.size(); ++offset) {
      if (save_affix::has_marker(c.data() + offset)) {
        marks.push_back(offset);
      }
    }
    for (size_t i = 0; i < marks.size(); ++i) {
      size_t k = 1;
      while (i + k < marks.size() && marks[i + k] == marks[i] + kNodeSize * k) {
        ++k;
      }
      if (marks[i] + kNodeSize * k == c.size() - 4 && k > n) {
        base = marks[i];
        n = k;
      }
    }
  }
  if (n == 0 || base < 4) {
    // 没找到节点链: 再看是不是"0 节点数组"(词条被全部删光, 只剩 [count=0][长度])。
    // 必须放在这里(确认无链之后) —— 正常物品的末节点负载尾部本身也是 0, 提前判会全部误判。
    if (c.size() >= 8 && GamFile::dw_at(c, c.size() - 8) == 0u) {
      affix_tail = 8;
      has_affixes = true;
    }
    return;
  }
  // 首节点前一个 dword = 词条数, 与链长自洽才认
  if (GamFile::dw_at(c, base - 4) != static_cast<uint32_t>(n)) return;
  affixes.reserve(n);
  for (size_t node_index = 0; node_index < n; ++node_index) {
    affixes.push_back(save_affix::read_node(c.data() + base + kNodeSize * node_index));
  }
  affix_tail = 4 + kNodeSize * n + 4;
  has_affixes = true;
}

}  // namespace poq
