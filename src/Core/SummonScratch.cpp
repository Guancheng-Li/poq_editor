#include "Core/SummonScratch.h"

#include <windows.h>

#include <map>
#include <stdexcept>

#include "Native/ProcessMemory.h"

namespace poq {

uintptr_t alloc_summon_scratch(ProcessMemory& mem) {
  const uintptr_t kBases[] = {0x70000000, 0x60000000, 0x50000000,
                              0x40000000, 0x30000000, 0x20000000};
  for (uintptr_t b : kBases) {
    try {
      const uintptr_t allocation = mem.alloc(0x4000, b);
      if (allocation >= 0x20000000 && allocation <= 0x7fffc000) return allocation;
      // ProcessMemory::alloc may fall back to any address. This allocation has
      // never been published to the game, so releasing an unsuitable result is safe.
      mem.free(allocation);
    } catch (...) {
    }
  }
  throw std::runtime_error(
      "秦兵 scratch 分配失败: 0x20000000~0x70000000 六级高地址全部被占用。"
      "为避免崩溃已放弃本次召唤(不落低地址), 请重启游戏后再试。");
}

uintptr_t intern_summon_scratch(ProcessMemory& mem, const std::vector<unsigned char>& bytes) {
  if (bytes.empty() || bytes.size() > 64 || bytes.back() != 0) {
    throw std::runtime_error("Invalid summon scratch string");
  }
  struct Arena {
    unsigned int pid = 0;
    unsigned long long creation = 0;
    uintptr_t base = 0;
    size_t used = 0;
    std::map<std::vector<unsigned char>, uintptr_t> strings;
  };
  static Arena arena;
  if (!mem.is_process_alive()) {
    throw std::runtime_error("Summon scratch owner has exited");
  }
  const auto identity = mem.process_creation_time();
  if (arena.pid != mem.target_pid() || arena.creation != identity) {
    arena = Arena{};
    arena.pid = mem.target_pid();
    arena.creation = identity;
  }
  if (const auto existing = arena.strings.find(bytes); existing != arena.strings.end()) {
    if (mem.read(existing->second, static_cast<int>(bytes.size())) != bytes) {
      throw std::runtime_error("Summon scratch string changed externally");
    }
    return existing->second;
  }
  if (arena.base == 0u) {
    arena.base = alloc_summon_scratch(mem);
  }
  // There are at most 600 distinct Q### tags: one 16 KiB arena is sufficient.
  if (bytes.size() > 0x4000 - arena.used) {
    throw std::runtime_error("Summon scratch arena is full");
  }
  const uintptr_t address = arena.base + arena.used;
  mem.write(address, bytes);
  if (mem.read(address, static_cast<int>(bytes.size())) != bytes) {
    throw std::runtime_error("Summon scratch verification failed");
  }
  arena.used += bytes.size();
  arena.strings.emplace(bytes, address);
  return address;
}

}  // namespace poq
