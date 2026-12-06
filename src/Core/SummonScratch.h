#pragma once

#include <cstdint>
#include <vector>

namespace poq {

class ProcessMemory;

// 秦兵 scratch: 六级高地址尝试, 失败抛错(禁止 ANY 低地址 —— 会被游戏踩崩)。
uintptr_t alloc_summon_scratch(ProcessMemory& mem);

// Immutable strings are shared within the same process lifetime and remain valid until exit.
uintptr_t intern_summon_scratch(ProcessMemory& mem, const std::vector<unsigned char>& bytes);

}  // namespace poq
