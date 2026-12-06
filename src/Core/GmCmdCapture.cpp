// Request-scoped scan fallback. No output hook or chronology is inferred from addresses.
#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

#include "Core/GmCmdCapturePolicy.h"
#include "Core/GmCmdInternal.h"

namespace poq::gm_cmd::detail {
namespace {

struct ScanResult {
  std::vector<OutputHit> hits;
  OutputSnapshot snapshot;
};

// Read bounded chunks with overlap, accepting only fully terminated strings whose
// beginning is known. Baseline and result scans use identical coverage and filters.
ScanResult scan_output(Ctx& ctx, const std::string& kind) {
  constexpr size_t kChunkBytes = 1024 * 1024;
  constexpr size_t kOverlapBytes = 16 * 1024;
  constexpr size_t kMaxBytes = 512 * 1024 * 1024;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(750);
  const std::string marker = utf8_to_gbk(kind == "look" ? kMarkObjs : kMarkExits);
  ScanResult result;
  size_t scanned_bytes = 0;
  const auto regions = ctx.mem.enumerate_regions();
  if (regions.empty()) {
    throw std::runtime_error("GM output scan: no readable regions");
  }
  for (const auto& region : regions) {
    for (size_t offset = 0; offset < region.size; offset += kChunkBytes) {
      if (scanned_bytes >= kMaxBytes || std::chrono::steady_clock::now() >= deadline) {
        result.snapshot.truncated = true;
        return result;
      }
      const size_t length = std::min(kChunkBytes + kOverlapBytes, region.size - offset);
      std::vector<unsigned char> bytes;
      try {
        bytes = ctx.mem.read(region.base + offset, static_cast<int>(length));
      } catch (...) {
        result.snapshot.unreadable.emplace_back(region.base + offset,
                                                region.base + offset + length);
        continue;
      }
      scanned_bytes += length;
      size_t start = offset == 0 ? 0 : find_nul_from(bytes, 0) + 1;
      size_t visited_strings = 0;
      while (start < bytes.size() && start < kChunkBytes) {
        if (++visited_strings % 4096 == 0 && std::chrono::steady_clock::now() >= deadline) {
          result.snapshot.truncated = true;
          return result;
        }
        const size_t end = find_nul_from(bytes, start);
        if (end == bytes.size()) {
          break;
        }
        const size_t text_length = end - start;
        if (text_length >= 3 && text_length <= kOverlapBytes) {
          const std::string raw(reinterpret_cast<const char*>(bytes.data() + start), text_length);
          bool relevant = false;
          if (kind == "objlist") {
            relevant = raw.find(kObjIdPrefix) != std::string::npos;
          } else if (ctx.ver->is_steam) {
            relevant = raw.find(marker) != std::string::npos;
          } else {
            // Include scene, head and entry lines everywhere before dispatch: an old
            // entry in a region without the old head must still be rejected later.
            relevant = raw.find('(') != std::string::npos || raw.find(':') != std::string::npos ||
                       raw.find(marker) != std::string::npos;
          }
          if (relevant) {
            std::string text = gbk_to_utf8(raw.data(), raw.size());
            if (!text.empty()) {
              const uintptr_t address = region.base + offset + start;
              result.snapshot.existing.emplace(address, text);
              result.hits.push_back({address, std::move(text), region.base});
            }
          }
        }
        start = end + 1;
      }
    }
  }
  return result;
}

CaptureResult partial(std::string text, const std::string& reason) {
  return {CaptureStatus::Partial, std::move(text), "GM output is partial: " + reason};
}

CaptureResult assemble130(const std::vector<OutputHit>& fresh, bool want_objects) {
  std::vector<OutputHit> heads;
  for (const auto& hit : fresh) {
    if (want_objects ? std::regex_search(hit.text, re_obj_head())
                     : hit.text.find(kMarkExits) != std::string::npos) {
      heads.push_back(hit);
    }
  }
  if (heads.size() != 1) {
    return partial({}, "missing or ambiguous fresh 1.30 header");
  }
  const auto& head = heads.front();
  std::set<std::string> scenes, exits, objects;
  for (const auto& hit : fresh) {
    const uintptr_t distance =
        hit.address > head.address ? hit.address - head.address : head.address - hit.address;
    if (hit.region != head.region || distance >= 0x8000) {
      continue;
    }
    const std::string line = trim(hit.text);
    std::smatch match;
    if (std::regex_match(line, re_scene())) {
      scenes.insert(line);
    } else if (std::regex_match(line, match, re_exit())) {
      exits.insert(match[1].str() + " : " + match[2].str() + "<" + match[3].str() + ">");
    } else if (std::regex_match(line, re_obj()) && line.find('%') == std::string::npos &&
               line.find("/ROOM") == std::string::npos && line.find("out :") == std::string::npos &&
               line.find(kMarkObjs) == std::string::npos) {
      objects.insert(line);
    }
  }
  std::string text = scenes.size() == 1 ? *scenes.begin() + "\n--------\n" : "";
  text += std::string(kMarkExits) + ":";
  for (const auto& exit : exits) {
    text += "\n" + exit;
  }
  if (want_objects) {
    text += "\n" + trim(head.text);
    for (const auto& object : objects) {
      text += "\n" + object;
    }
    std::smatch match;
    if (!std::regex_search(head.text, match, re_obj_head())) {
      return partial(std::move(text), "missing object count");
    }
    const auto expected = std::stoull(match[1].str());
    if (scenes.size() != 1 ||
        !output_count_complete(static_cast<size_t>(expected), objects.size())) {
      return partial(std::move(text), "fresh scene/object count mismatch; old lines excluded");
    }
  } else if (scenes.size() != 1 || exits.empty()) {
    return partial(std::move(text), "missing fresh scene or exits; old lines excluded");
  }
  return {CaptureStatus::Complete, std::move(text), {}};
}

CaptureResult assemble_objlist(const std::vector<OutputHit>& fresh) {
  std::map<std::string, std::string> entries;
  for (const auto& hit : fresh) {
    for (auto entry = std::sregex_iterator(hit.text.begin(), hit.text.end(), re_obj_entry());
         entry != std::sregex_iterator(); ++entry) {
      const auto& match = *entry;
      const auto inserted = entries.emplace(match[4].str(), match.str());
      if (!inserted.second && inserted.first->second != match.str()) {
        return partial({}, "conflicting fresh objlist entries");
      }
    }
  }
  std::string text = "物体个数 : " + std::to_string(entries.size());
  for (const auto& entry : entries) {
    text += "\n\t" + entry.second;
  }
  // There is no verified total/end marker for this command. Never promote a subset
  // of changed entries to a complete object database, even when dispatch returned 1.
  return partial(std::move(text), "objlist has no verified completion marker or total");
}

}  // namespace

bool look_stats_complete(const std::string& text) {
  std::smatch match;
  if (!std::regex_search(text, match, re_look_count())) {
    return false;
  }
  const auto expected = std::stoull(match[1].str());
  const std::string tail = text.substr(static_cast<size_t>(match.position() + match.length()));
  size_t observed = 0;
  for (const auto& line : split_lines(tail)) {
    if (std::regex_match(trim(line), re_look_obj())) {
      ++observed;
    }
  }
  return output_count_complete(static_cast<size_t>(expected), observed);
}

CaptureResult capture_fresh_output(Ctx& ctx, const std::string& kind) {
  const ScanResult before = scan_output(ctx, kind);
  if (before.snapshot.truncated) {
    return partial({}, "baseline exceeded scan budget; command was not dispatched");
  }
  const DispatchResult dispatch = send_command(ctx, kind, "");
  const auto dispatched = [](CaptureResult result) {
    result.dispatched = true;
    return result;
  };
  if (dispatch.process_gone || dispatch.failed) {
    return dispatched({CaptureStatus::DispatchFailed, {}, "GM dispatch failed or target exited"});
  }
  if (dispatch.timed_out) {
    return dispatched(
        {CaptureStatus::TimedOut, {}, "GM dispatch timed out; remote buffer retained"});
  }
  if (dispatch.value != 1) {
    return dispatched({CaptureStatus::Rejected,
                       {},
                       "GM command rejected, return=" + std::to_string(dispatch.value)});
  }
  const ScanResult after = scan_output(ctx, kind);
  std::vector<OutputHit> fresh;
  for (const auto& hit : after.hits) {
    if (before.snapshot.is_fresh(hit)) {
      fresh.push_back(hit);
    }
  }
  bool lost_coverage = false;
  for (const auto& range : after.snapshot.unreadable) {
    if (std::find(before.snapshot.unreadable.begin(), before.snapshot.unreadable.end(), range) ==
        before.snapshot.unreadable.end()) {
      lost_coverage = true;
    }
  }
  if (after.snapshot.truncated || lost_coverage) {
    return dispatched(partial({}, "result scan incomplete; no complete result can be established"));
  }
  if (fresh.empty()) {
    return dispatched(
        {CaptureStatus::NoFreshOutput,
         {},
         "GM produced no observable fresh output (unchanged reused text is unprovable)"});
  }
  if (kind == "objlist") {
    return dispatched(assemble_objlist(fresh));
  }
  if (!ctx.ver->is_steam) {
    return dispatched(assemble130(fresh, kind == "look"));
  }
  // Distinct copies may be produced during formatting. Identical copies are harmless;
  // different candidates are ambiguous and cannot be ranked by address or length.
  std::set<std::string> candidates;
  for (const auto& hit : fresh) {
    candidates.insert(hit.text);
  }
  if (candidates.size() != 1) {
    return dispatched(partial({}, "multiple different fresh output blocks"));
  }
  std::string text = *candidates.begin();
  if (kind == "look" && !look_stats_complete(text)) {
    return dispatched(partial(std::move(text), "fresh object count mismatch"));
  }
  if (kind == "dir") {
    const auto lines = split_lines(text);
    const bool has_exit = std::any_of(lines.begin(), lines.end(), [](const std::string& line) {
      return std::regex_match(trim(line), re_exit());
    });
    if (!has_exit) {
      return dispatched(partial(std::move(text), "fresh exit block has no verified exit line"));
    }
  }
  return dispatched({CaptureStatus::Complete, std::move(text), {}});
}

}  // namespace poq::gm_cmd::detail
