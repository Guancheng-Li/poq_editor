#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace poq::gm_cmd::detail {

struct OutputHit {
  uintptr_t address = 0;
  std::string text;
  uintptr_t region = 0;
};

// Address ordering never establishes chronology. A baseline also records failed reads,
// so memory becoming readable cannot turn an unobserved old string into fresh output.
struct OutputSnapshot {
  std::map<uintptr_t, std::string> existing;
  std::vector<std::pair<uintptr_t, uintptr_t>> unreadable;
  bool truncated = false;

  bool is_fresh(const OutputHit& hit) const {
    if (truncated) {
      return false;
    }
    for (const auto& range : unreadable) {
      if (hit.address >= range.first && hit.address < range.second) {
        return false;
      }
    }
    const auto previous = existing.find(hit.address);
    return previous == existing.end() || previous->second != hit.text;
  }
};

inline bool output_count_complete(size_t expected, size_t observed) {
  return expected == observed;
}

}  // namespace poq::gm_cmd::detail
