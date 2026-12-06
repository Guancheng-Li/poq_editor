#pragma once

// 词条"颜色 + 激活"六项选项。内存道具页、GAM 道具页、USE 道具页原本各写一份
// 相同的文案与双向转换, 集中到这里, 避免三处走样。
//
// 颜色值: 0 白, 1 蓝(K), 2 浅蓝(再按激活拆两项), 3 金(Z), 4 不显示。

#include <cstdint>

namespace poq {

namespace AffixColor {

/// 下拉框的六项文案(与三处原有顺序一致)。
const char* const* labels();
/// 选项个数(固定 6)。
int label_count();

/// (颜色, 激活) -> 下拉下标。未知颜色返回 5(不显示), 便于"未编辑时原样保留"。
int index_of(uint32_t color, uint32_t active);

/// 下拉下标 -> (颜色, 激活)。越界按"不显示"处理。
void value_of(int index, uint32_t* color, uint32_t* active);

}  // namespace AffixColor

}  // namespace poq
