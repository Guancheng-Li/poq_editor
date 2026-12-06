#pragma once
// 道具 tab 状态(从 App 拆出): 含 ItemProperty、基础字段控件、原始内存查看缓冲等。
// ItemTab* / TabChar(读写) / MainWindowAuxTabs 等 include; App.h 不拉 ItemProperty.h。

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "Core/GameModder.h"
#include "Core/ItemProperty.h"
#include "UI/AppCommon.h"

namespace poq {

struct AppItemState {
  std::vector<EnumComboOptions> basic_enum_options;  // 与 AppCfgState::basic_fields 平行

  struct BasicWidget {
    bool is_enum = false;
    int intval = 0;
    int enum_val = 0;
    char strbuf[256] = {0};
  };
  std::vector<BasicWidget> basic;

  std::vector<ItemProperty> attrs;
  std::vector<bool> attr_sel;
  // Parallel to editable rows; indices refer to the immutable read snapshot, never nodes.
  std::vector<std::optional<size_t>> attr_source_indices;

  BasicState current_basic;
  std::vector<ItemProperty> current_attrs;
  bool has_current_snapshot = false;
  uint64_t edit_revision = 0;
  std::optional<GameModder::ItemTarget> current_snapshot_target;

  void clear_current_snapshot() {
    ++edit_revision;
    current_basic = BasicState{};
    current_attrs.clear();
    attr_source_indices.clear();
    current_snapshot_target.reset();
    has_current_snapshot = false;
  }

  void adopt_saved_attributes(std::vector<ItemProperty> saved_attributes, size_t existing_rows,
                              const std::pair<int, int>& written_skipped) {
    ++edit_revision;
    std::vector<std::optional<size_t>> sources(saved_attributes.size());
    const bool counts_match =
        written_skipped.first >= 0 && written_skipped.second >= 0 &&
        static_cast<size_t>(written_skipped.first) == saved_attributes.size() &&
        static_cast<size_t>(written_skipped.first) + static_cast<size_t>(written_skipped.second) ==
            attrs.size();
    if (counts_match) {
      // With no skipped rows, every target survives even if the game removed its old node.
      // Partial allocations expose no per-row result, so retain only the guaranteed prefix.
      const size_t retained_rows =
          written_skipped.second == 0 ? attrs.size() : (std::min)(existing_rows, attrs.size());
      for (size_t row = 0;
           row < retained_rows && row < sources.size() && row < attr_source_indices.size(); ++row) {
        sources[row] = attr_source_indices[row];
      }
    }
    attr_source_indices = std::move(sources);
    attrs = std::move(saved_attributes);
  }

  std::optional<GameModder::ItemTarget> loaded_target;

  std::vector<ItemProperty> last_attrs;
  std::string last_name;
  std::string last_alias;
  int last_type = -1;
  uintptr_t last_item_base = 0;

  char raw_addr[64] = {0};
  char raw_size[16] = {0};
  char raw_hex[131072] = {0};

  std::vector<uint32_t> attr_ids;
  std::vector<uint32_t> color_ids;
  std::vector<uint32_t> percent_ids;
};

}  // namespace poq
