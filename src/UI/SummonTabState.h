#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace poq {

struct SummonTabState {
  bool summon_active = false;
  bool summon_restore_pending = false;
  unsigned int summon_pid = 0;
  uint64_t summon_process_creation = 0;
  std::string summon_applied_description;
  std::string summon_version;
  std::string summon_module;
  std::string summon_log;
  std::string summon_mode_cache;  // Last version rendered by the tab.
  int sm_group = 0;               // 0 = companion, 1 = ally.
  int sm_count = 0;               // v1.30 count limit. Zero uses the skill default.
  float summon_hp_accum = 0.0f;
  int sm_kind = 0;  // 0 = beast, 1 = assassin, 2 = Qin soldier, 3 = type-table entry.
  int sm_mon = 0;
  bool sm_beast_wild = false;
  int sm_beast_sub = 0;
  std::vector<std::string> sm_beast_wild_items;
  int sm_misc = 0;
  char sm_misc_search[64] = "";
  std::vector<int> sm_misc_recs;  // Record indices in the same order as sm_misc_items.
  std::vector<std::string> sm_misc_items;
  int sm_assassin = 0;
  int sm_soldier = 0;
  std::vector<int> sm_sub_items;  // Indices in the unfiltered subcategory list.
  int sm_sub = -1;
};

}  // namespace poq
