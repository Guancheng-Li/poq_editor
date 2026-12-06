#include "UI/UiAffixColor.h"

namespace poq {
namespace AffixColor {

namespace {

// 与三处原有文案逐字一致(含括号与字母标记)。
const char* const kLabels[] = {"白色",    "蓝色(K)", "浅蓝色激活(C)", "浅蓝色未激活(H)",
                               "金色(Z)", "不显示"};
constexpr int kLabelCount = 6;

}  // namespace

const char* const* labels() {
  return kLabels;
}

int label_count() {
  return kLabelCount;
}

int index_of(uint32_t color, uint32_t active) {
  switch (color) {
    case 0:
      return 0;
    case 1:
      return 1;
    case 2:
      if (active != 0) {
        return 2;  // 浅蓝激活
      }
      return 3;  // 浅蓝未激活
    case 3:
      return 4;
    default:
      return 5;  // 4 及未知颜色 -> 不显示
  }
}

void value_of(int index, uint32_t* color, uint32_t* active) {
  if (color == nullptr || active == nullptr) {
    return;
  }
  switch (index) {
    case 0:
      *color = 0;
      *active = 1;
      break;
    case 1:
      *color = 1;
      *active = 1;
      break;
    case 2:
      *color = 2;
      *active = 1;
      break;
    case 3:
      *color = 2;
      *active = 0;
      break;
    case 4:
      *color = 3;
      *active = 1;
      break;
    default:
      *color = 4;
      *active = 1;
      break;
  }
}

}  // namespace AffixColor
}  // namespace poq
