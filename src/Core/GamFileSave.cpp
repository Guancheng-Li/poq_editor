#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <limits>
#include <map>
#include <vector>

#include "Core/GamFile.h"
#include "Core/GamFileInternal.h"
#include "Native/ProcessMemoryDetail.h"

namespace poq {
namespace {

constexpr size_t kFirstLengthOffset = 0x5C;
constexpr uint8_t kFirstLengthKey = 0x61;
constexpr size_t kWordSize = sizeof(uint32_t);

void write_x59_word(std::vector<uint8_t>& bytes, size_t offset, uint32_t value,
                    uint8_t key = 0x59) {
  for (size_t byte_index = 0; byte_index < kWordSize; ++byte_index) {
    bytes[offset + byte_index] =
        static_cast<uint8_t>(value >> (8 * byte_index)) ^ static_cast<uint8_t>(key + byte_index);
  }
}

template<typename MoveOffset>
bool update_length_echoes(std::vector<uint8_t>& bytes, std::map<size_t, size_t>& echo_starts,
                          MoveOffset move_offset, std::string& err) {
  std::map<size_t, size_t> moved_echo_starts;
  for (const auto& [old_echo, old_start] : echo_starts) {
    const size_t new_echo = move_offset(old_echo);
    const size_t new_start = move_offset(old_start);
    const size_t old_length = old_echo - old_start + kWordSize;
    if (new_start > new_echo || new_echo > bytes.size() || bytes.size() - new_echo < kWordSize ||
        GamFile::x59_dw(bytes, new_echo) != old_length) {
      err = "容器尾部长度字段位置异常: " + std::to_string(old_echo);
      return false;
    }
    const size_t new_length = new_echo - new_start + kWordSize;
    if (new_length > std::numeric_limits<uint32_t>::max() ||
        !moved_echo_starts.emplace(new_echo, new_start).second) {
      err = "容器尾部长度超出范围或位置重叠";
      return false;
    }
    if (new_length != old_length) {
      write_x59_word(bytes, new_echo, static_cast<uint32_t>(new_length));
    }
  }
  echo_starts = std::move(moved_echo_starts);
  return true;
}

bool update_first_length(std::vector<uint8_t>& bytes, size_t data_start, size_t new_end,
                         uint32_t& first_length, std::string& err) {
  if (new_end < data_start || new_end > bytes.size() ||
      new_end - data_start > std::numeric_limits<uint32_t>::max()) {
    err = "首容器长度异常";
    return false;
  }
  first_length = static_cast<uint32_t>(new_end - data_start);
  write_x59_word(bytes, kFirstLengthOffset, first_length, kFirstLengthKey);
  return true;
}

}  // namespace

bool GamFile::save(GamFile& f, const std::string& out_path,
                   const std::vector<std::pair<int, std::vector<uint8_t>>>& added,
                   std::string& err) {
  return gamfile_detail::save_with_write_ops(f, out_path, added, err, {});
}

bool gamfile_detail::save_with_write_ops(
    GamFile& f, const std::string& out_path,
    const std::vector<std::pair<int, std::vector<uint8_t>>>& added, std::string& err,
    const SaveFileWriteOps& ops) {
  err.clear();
  // 全程在副本上做重排/插入, 写盘成功后才把结果发布给 f。
  // 之前中途 f = std::move(tf) / f.cont_len 会在写盘前改掉调用方状态,
  // 写盘失败时调用方就带着"半改过"的场景去重试。
  GamFile work = f;
  auto expected_echo_starts = f.length_echo_starts;
  uint32_t expected_first_length = f.cont_len;
  const bool has_first_span = f.buf.size() >= kFirstLengthOffset + kWordSize &&
                              f.dataoff <= f.buf.size() && f.cont_len >= kWordSize &&
                              f.cont_len <= f.buf.size() - f.dataoff;
  std::vector<std::pair<int, const std::vector<uint8_t>*>> insertions;
  insertions.reserve(added.size());
  for (const auto& [container_index, record] : added) {
    if (container_index < 0 || static_cast<size_t>(container_index) >= work.containers.size()) {
      err = "插入目标容器不存在";
      return false;
    }
    insertions.emplace_back(container_index, &record);
  }
  // 内容一旦比原来短, 游戏按固定偏移读的字段就会错位(实测: 地上物品消失)。
  // 这里先把所有"变短的" dirty 物品补回原长度(在 G_Info 尾部补空格)。
  for (auto& it : work.items)
    if (it.dirty && !it.is_new && !it.removed && it.content.size() < it.len)
      it.pad_content_to(it.len);

  // 先判断是否有长度变化的 dirty 物品(词条改长/改短/加词条)或被删物品
  bool need_relayout = false;
  for (const auto& it : work.items)
    if (!it.is_new && (it.removed || (it.dirty && it.content.size() != it.len))) {
      need_relayout = true;
      break;
    }

  std::vector<uint8_t> b = work.buf;
  if (need_relayout) {
    // Rebuild changed records in file order, then move and update verified length fields.
    std::vector<int> idx;
    for (size_t i = 0; i < work.items.size(); ++i)
      if (!work.items[i].is_new && (work.items[i].dirty || work.items[i].removed)) {
        idx.push_back(static_cast<int>(i));
      }
    std::sort(idx.begin(), idx.end(), [&](int a, int c) {
      return work.items[static_cast<size_t>(a)].pos < work.items[static_cast<size_t>(c)].pos;
    });
    std::vector<uint8_t> nb;
    nb.reserve(work.buf.size() + 0x100);
    nb.insert(nb.end(), work.buf.begin(), work.buf.begin() + work.dataoff);  // 保留文件头
    size_t src = work.dataoff;
    for (int i : idx) {
      const auto& it = work.items[static_cast<size_t>(i)];
      if (it.pos < src) {
        err = "重排冲突(位置异常)";
        return false;
      }
      nb.insert(nb.end(), work.buf.begin() + src, work.buf.begin() + it.pos);
      if (!it.removed) {  // 删除帧: 不加回(即丢弃)
        std::vector<uint8_t> rec;
        GamItem::build_record(it, rec);
        nb.insert(nb.end(), rec.begin(), rec.end());
      }
      src = it.pos + 4 + it.len + 8;
    }
    nb.insert(nb.end(), work.buf.begin() + src, work.buf.end());
    // 平移量: delta_at(旧位置) = 该位置之前所有变更物品的长度差之和(removed 为负)
    auto delta_at = [&](size_t old_pos) -> long long {
      long long d = 0;
      for (int i : idx) {
        const auto& it = work.items[static_cast<size_t>(i)];
        if (it.pos < old_pos) {
          if (it.removed)
            d -= static_cast<long long>(4 + it.len + 8);
          else
            d += static_cast<long long>(it.content.size()) - static_cast<long long>(it.len);
        }
      }
      return d;
    };
    const auto relocated_offset = [&](size_t offset) {
      return static_cast<size_t>(static_cast<long long>(offset) + delta_at(offset));
    };
    // 递减被删物品所属组的计数(写在平移后的位置)
    {
      std::map<size_t, int> dec;
      for (int i : idx)
        if (work.items[static_cast<size_t>(i)].removed &&
            work.items[static_cast<size_t>(i)].cnt_off)
          dec[work.items[static_cast<size_t>(i)].cnt_off] += 1;
      for (auto& kv : dec) {
        size_t off_old = kv.first;
        size_t off_new = relocated_offset(off_old);
        if (off_old + 4 > work.buf.size() || off_new + 4 > nb.size()) continue;
        uint32_t c = GamFile::x59_dw(work.buf, off_old);
        uint32_t nc =
            (c >= static_cast<uint32_t>(kv.second)) ? c - static_cast<uint32_t>(kv.second) : 0;
        write_x59_word(nb, off_new, nc);
      }
    }
    if (!update_length_echoes(nb, expected_echo_starts, relocated_offset, err)) {
      return false;
    }
    if (has_first_span &&
        !update_first_length(nb, work.dataoff,
                             relocated_offset(work.dataoff + expected_first_length),
                             expected_first_length, err)) {
      return false;
    }
    b = std::move(nb);
    // 重读一遍, 刷新容器锚点/cont_len(供下方新增插入使用)
    poq::GamFile tf;
    tf.buf = std::move(b);
    if (!gamfile_detail::parse_loaded(tf, work.path, err)) return false;
    for (auto& insertion : insertions) {
      const GamContainer& old_container = work.containers[static_cast<size_t>(insertion.first)];
      const size_t new_start = relocated_offset(old_container.start);
      const auto destination = std::find_if(
          tf.containers.begin(), tf.containers.end(), [&](const GamContainer& candidate) {
            return candidate.start == new_start && candidate.alias == old_container.alias;
          });
      if (destination == tf.containers.end()) {
        err = "重排后找不到插入目标容器: " + old_container.alias;
        return false;
      }
      insertion.first = static_cast<int>(destination - tf.containers.begin());
    }
    work = std::move(tf);
    b = work.buf;
  } else {
    // 等长: 就地重写 dirty 物品; 跳过 is_new
    for (auto& it : work.items) {
      if (!it.dirty || it.is_new) continue;
      if (it.content.size() != it.len) {
        err = "物品内容长度变化需走插入流程";
        return false;
      }
      if (it.pos + 4 + it.len + 8 > work.buf.size()) {
        err = "物品位置越界";
        return false;
      }
      std::vector<uint8_t> lenb, ccb, cntb, totb;
      gamfile_detail::raw_x59_range(reinterpret_cast<const uint8_t*>(&it.len), 4, 0x59, lenb);
      gamfile_detail::raw_x59_range(it.content.data(), it.content.size(), 0x59, ccb);
      uint32_t zero = 0;
      gamfile_detail::raw_x59_range(reinterpret_cast<const uint8_t*>(&zero), 4, 0x59, cntb);
      uint32_t tot = it.len + 12;
      gamfile_detail::raw_x59_range(reinterpret_cast<const uint8_t*>(&tot), 4, 0x59, totb);
      size_t q = it.pos;
      memcpy(&b[q], lenb.data(), 4);
      q += 4;
      memcpy(&b[q], ccb.data(), ccb.size());
      q += ccb.size();
      memcpy(&b[q], cntb.data(), 4);
      q += 4;
      memcpy(&b[q], totb.data(), 4);
    }
  }
  // 从文件末尾向前插入, 让剩余容器的计数位置和插入锚点保持有效。
  std::stable_sort(insertions.begin(), insertions.end(), [&](const auto& left, const auto& right) {
    return work.containers[static_cast<size_t>(left.first)].insert_pos >
           work.containers[static_cast<size_t>(right.first)].insert_pos;
  });
  std::map<size_t, size_t> inserted_through;
  for (const auto& [container_index, record] : insertions) {
    const auto& rec = *record;
    const GamContainer& c = work.containers[static_cast<size_t>(container_index)];
    size_t pos_at = c.insert_pos;
    size_t cnt_off = c.insert_cnt_off;
    if (pos_at > work.buf.size() || cnt_off < c.start || cnt_off > pos_at ||
        pos_at - cnt_off < kWordSize) {
      err = "插入位置异常";
      return false;
    }
    // bump count (x59 编码)
    uint32_t old_c = GamFile::x59_dw(b, cnt_off);
    if (old_c >= kMaxGroupChildren) {
      char hb[128];
      std::snprintf(hb, sizeof(hb), "计数异常(容器 %s 计数偏移=0x%X 值=0x%X)", c.alias.c_str(),
                    static_cast<unsigned>(cnt_off), static_cast<unsigned>(old_c));
      err = hb;
      return false;
    }
    write_x59_word(b, cnt_off, old_c + 1);
    b.insert(b.begin() + static_cast<ptrdiff_t>(pos_at), rec.begin(), rec.end());
    inserted_through[pos_at] += rec.size();
  }
  if (!inserted_through.empty()) {
    size_t inserted_bytes = 0;
    for (auto& entry : inserted_through) {
      inserted_bytes += entry.second;
      entry.second = inserted_bytes;
    }
    const auto bytes_inserted_through = [&](size_t offset) -> size_t {
      const auto next = inserted_through.upper_bound(offset);
      return next == inserted_through.begin() ? 0 : std::prev(next)->second;
    };
    const auto relocate_after_insertions = [&](size_t offset) {
      return offset + bytes_inserted_through(offset);
    };
    if (!update_length_echoes(b, expected_echo_starts, relocate_after_insertions, err)) {
      return false;
    }
    const size_t first_end = work.dataoff + expected_first_length;
    // If a group with no trailer ends here, its append anchor is exactly first_end.
    // Its count precedes the anchor, so the new record belongs in the first region.
    if (has_first_span &&
        !update_first_length(b, work.dataoff, first_end + bytes_inserted_through(first_end),
                             expected_first_length, err)) {
      return false;
    }
  }
  // Tolerant parsing accepts unknown trailers. Check the known fields carried
  // from the original layout before reparsing can discard any of them.
  for (const auto& [echo_offset, group_start] : expected_echo_starts) {
    if (GamFile::x59_dw(b, echo_offset) != echo_offset - group_start + kWordSize) {
      err = "写盘前复验失败: 容器尾部长度不符";
      return false;
    }
  }
  if (has_first_span &&
      GamFile::x59_dw(b, kFirstLengthOffset, kFirstLengthKey) != expected_first_length) {
    err = "写盘前复验失败: 首容器头部长度不符";
    return false;
  }
  // 写盘: 先写同目录临时文件, 逐项检查写入与关闭结果, 成功后才原子替换目标。
  // 之前直接以 "wb" 打开目标且不检查 fwrite/fclose, 短写或刷盘失败会被当成成功,
  // 原档还会被半截内容覆盖。
  const std::wstring target = mem_detail::utf8_to_wide(out_path);
  if (target.empty()) {
    err = "路径编码失败: " + out_path;
    return false;
  }
  // 发布用的状态必须来自"最终要写出去的字节 b", 而不是 work:
  // 等长路径只改了 b(work.buf 仍是旧内容), 新增路径的插入位置/计数也只落在 b 上。
  // 先在内存里重解析 b, 既校验候选文件可被正常加载, 也得到与文件一致的位置/计数,
  // 且重解析后 is_new/removed 全部清零, 第二次保存不会把同一批物品再插一遍。
  GamFile published;
  published.buf = b;
  if (!gamfile_detail::parse_loaded(published, work.path, err)) {
    err = "写盘前复验失败: " + err;
    return false;
  }
  const std::wstring temp = target + L".gamtmp";
  FILE* fp = _wfopen(temp.c_str(), L"wb");
  if (!fp) {
    err = "无法写入临时文件: " + out_path;
    return false;
  }
  if (!write_save_bytes_and_close(fp, b, ops)) {
    ::DeleteFileW(temp.c_str());
    err = "写入临时文件失败(磁盘空间或权限?)";
    return false;
  }
  if (!::MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) {
    ::DeleteFileW(temp.c_str());
    err = "替换源文件失败(文件可能被占用): " + out_path;
    return false;
  }
  // 落盘成功后才发布状态, 且发布的正是写出去的那份字节。
  f = std::move(published);
  return true;
}

}  // namespace poq
