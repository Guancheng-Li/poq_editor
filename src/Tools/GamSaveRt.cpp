// GamSaveRt —— GAM 保存路径离线回归(不进主 exe)。
//
// 对应 docs/20261130_refactor_review_261201v1.md 的 R1-C02 与 Round2 comment 的 R2-C01/C02/C04:
// 全部通过正常的 GamFile::save 入口, 在测试目录下的副本上执行
//   等长改值 / 新增词条节点 / 删除词条节点(含 1->0 边界) / 清空词条 /
//   复制新增物品(按 UI 真实入口建立 is_new 状态) / 替换失败与重试(等长与变长)
// 每次写完都重新打开(cold load)并核对, 同时比对未编辑记录的字节。
//
// 用法:
//   GamSaveRt.exe <gam 样本> <测试目录>
//   GamSaveRt.exe --self-check <gam 样本>
//                       仅验证"源样本保护": 传入与输出同名的源路径, 断言源文件不被删除
//
// 退出码: 0 = 全部通过; 1 = 有失败; 2 = 没有失败但没有覆盖(存在跳过项)。
// 源样本只读: 任何输出路径都不会指向源文件本身, 冲突在复制之前就被拒绝。

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "Core/GamFile.h"
#include "Core/GamFileInternal.h"
#include "Native/ProcessMemoryDetail.h"
#include "UI/GamItemSelection.h"

namespace {

int g_failures = 0;
int g_skipped = 0;

void check(bool ok, const char* what) {
  std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
  if (!ok) ++g_failures;
}

/// 记录一项"未验证": 不计入失败, 但会让最终结果变成"未完整覆盖"(退出码 2)。
void skip(const char* what) {
  std::printf("  [SKIP] %s\n", what);
  ++g_skipped;
}

std::string narrow(const std::wstring& wide) {
  return poq::mem_detail::wide_to_utf8(wide);
}

bool read_all(const std::string& path, std::vector<uint8_t>* out) {
  const std::wstring wide = poq::mem_detail::utf8_to_wide(path);
  FILE* fp = _wfopen(wide.c_str(), L"rb");
  if (!fp) return false;
  fseek(fp, 0, SEEK_END);
  const long size = ftell(fp);
  fseek(fp, 0, SEEK_SET);
  out->resize(size > 0 ? static_cast<size_t>(size) : 0);
  const bool ok = out->empty() || std::fread(out->data(), 1, out->size(), fp) == out->size();
  fclose(fp);
  return ok;
}

/// 把路径规范成"绝对、小写、无反斜杠重复"的形式, 用于判断两个路径是否指向同一文件。
std::wstring canonical_path(const std::wstring& path) {
  if (path.empty()) return std::wstring();
  wchar_t full[MAX_PATH * 2] = {0};
  DWORD size = ::GetFullPathNameW(path.c_str(), MAX_PATH * 2, full, nullptr);
  std::wstring out;
  if (size > 0 && size <= MAX_PATH * 2) {
    out.assign(full, size);
  } else {
    out = path;
  }
  // 统一分隔符并折叠重复
  std::wstring folded;
  folded.reserve(out.size());
  for (wchar_t ch : out) {
    if (ch == L'/') ch = L'\\';
    if (ch == L'\\' && !folded.empty() && folded.back() == L'\\') continue;
    folded.push_back(static_cast<wchar_t>(::towlower(ch)));
  }
  // 去掉结尾反斜杠(根目录除外)
  while (folded.size() > 3 && folded.back() == L'\\') folded.pop_back();
  return folded;
}

/// 复制源样本到 <dir>\<name>.gam。
/// 任何输出路径与源文件相同时立刻拒绝, 且在删除目标之前就判定 —— 这是 R2-C01 的核心。
bool prepare_copy(const std::string& source, const std::wstring& dir, const wchar_t* name,
                  std::string* copy_path) {
  if (source.empty()) return false;
  const std::wstring wide_source = poq::mem_detail::utf8_to_wide(source);
  const std::wstring target = dir + L"\\" + name;
  if (canonical_path(wide_source) == canonical_path(target)) {
    std::printf("  [ERR] 输出路径与源样本相同, 拒绝执行: %s\n", source.c_str());
    return false;
  }
  if (!::CopyFileW(wide_source.c_str(), target.c_str(), FALSE)) return false;
  *copy_path = narrow(target);
  return true;
}

/// 找一件"带词条链、且不是新增"的物品下标; 找不到返回 -1。
int find_affix_item(const poq::GamFile& file, bool allow_empty, size_t skip_count = 0) {
  size_t seen = 0;
  for (size_t i = 0; i < file.items.size(); ++i) {
    const poq::GamItem& item = file.items[i];
    if (item.is_new) continue;
    if (!item.has_affixes) continue;
    if (!allow_empty && item.affixes.empty()) continue;
    if (item.content.size() != item.len) continue;
    if (seen++ == skip_count) return static_cast<int>(i);
  }
  return -1;
}

/// 同一容器内的同名同格记录按出现顺序编号。
struct ItemIdentity {
  std::string alias;
  int container = -1;
  size_t ordinal = 0;
  bool has_slot = false;
  int32_t slot = 0;
};

bool same_identity(const ItemIdentity& left, const ItemIdentity& right) {
  return std::tie(left.container, left.alias, left.has_slot, left.slot, left.ordinal) ==
         std::tie(right.container, right.alias, right.has_slot, right.slot, right.ordinal);
}

/// 逐件记录的字节指纹: 别名(用于定位)、内容长度、词条节点原样、保留字段。
struct ItemFingerprint {
  ItemIdentity identity;
  uint32_t len = 0;
  std::vector<uint8_t> content;
};

/// 为每件物品建立身份: 先按容器归属, 再按"同容器内同别名+同格位"的出现次序编号。
/// 不属于任何容器的物品 container = -1, 仍按全局出现次序编号, 保证身份唯一。
std::vector<ItemIdentity> build_identities(const poq::GamFile& file, int excluded_index = -1) {
  std::vector<ItemIdentity> identities(file.items.size());
  for (size_t container_index = 0; container_index < file.containers.size(); ++container_index) {
    for (int item_index : file.containers[container_index].item_idx) {
      if (item_index >= 0 && static_cast<size_t>(item_index) < identities.size()) {
        identities[static_cast<size_t>(item_index)].container = static_cast<int>(container_index);
      }
    }
  }
  std::map<std::tuple<int, std::string_view, bool, int32_t>, size_t> occurrences;
  for (size_t item_index = 0; item_index < identities.size(); ++item_index) {
    if (static_cast<int>(item_index) == excluded_index) {
      continue;
    }
    const auto& item = file.items[item_index];
    ItemIdentity& identity = identities[item_index];
    identity.alias = item.alias;
    identity.slot = item.get_field("f_124", &identity.has_slot);
    const auto key = std::make_tuple(identity.container, std::string_view(item.alias),
                                     identity.has_slot, identity.slot);
    identity.ordinal = occurrences[key]++;
  }
  return identities;
}

/// 按身份在 GamFile 里重新定位物品; 找不到返回 -1。
int find_by_identity(const poq::GamFile& file, const ItemIdentity& wanted) {
  const std::vector<ItemIdentity> ids = build_identities(file);
  for (size_t i = 0; i < ids.size(); ++i) {
    if (same_identity(ids[i], wanted)) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

std::vector<ItemFingerprint> fingerprint(const poq::GamFile& file, int excluded_index = -1) {
  const std::vector<ItemIdentity> ids = build_identities(file, excluded_index);
  std::vector<ItemFingerprint> out;
  out.reserve(file.items.size());
  for (size_t i = 0; i < file.items.size(); ++i) {
    if (static_cast<int>(i) == excluded_index) {
      continue;
    }
    const poq::GamItem& item = file.items[i];
    ItemFingerprint f;
    f.identity = ids[i];
    f.len = item.len;
    f.content = item.content;
    out.push_back(std::move(f));
  }
  return out;
}

/// 取某件物品的身份(会为整份文件建立一次索引, 调用频率低, 不做缓存)。
ItemIdentity identity_of(const poq::GamFile& file, int item_index) {
  const std::vector<ItemIdentity> ids = build_identities(file);
  if (item_index < 0 || static_cast<size_t>(item_index) >= ids.size()) {
    return ItemIdentity();
  }
  return ids[static_cast<size_t>(item_index)];
}

/// 比较多件物品的字节, 返回第一个不同项的说明(空串 = 全部一致)。
/// 检查数量和完整的记录顺序, 以捕获尾部丢失和顺序变化。
std::string compare_untouched(const std::vector<ItemFingerprint>& before,
                              const std::vector<ItemFingerprint>& after) {
  if (before.size() != after.size()) {
    return "未编辑记录数量变化: " + std::to_string(before.size()) + " -> " +
           std::to_string(after.size());
  }
  for (size_t index = 0; index < before.size(); ++index) {
    const auto& original = before[index];
    const auto& reloaded = after[index];
    if (!same_identity(original.identity, reloaded.identity)) {
      return "未编辑记录身份或顺序变化: " + original.identity.alias;
    }
    if (original.len != reloaded.len || original.content != reloaded.content) {
      return "未编辑记录字节变化: " + original.identity.alias;
    }
  }
  return {};
}

/// 用例 1: 等长改值。只改一件物品的固定价格字段, 该物品以外的记录逐字节保持。
bool case_equal_length(const std::string& source, const std::wstring& dir) {
  std::printf("\n== case: 等长改值\n");
  std::string path;
  if (!prepare_copy(source, dir, L"pocase_equal.gam", &path)) {
    skip("等长改值: 无法准备副本");
    return false;
  }
  poq::GamFile base;
  std::string err;
  if (!poq::GamFile::load(path, base, err)) {
    check(false, "等长改值: 加载副本");
    return false;
  }
  const int index = find_affix_item(base, /*allow_empty=*/false);
  if (index < 0) {
    skip("等长改值: 样本里没有带词条的物品");
    return true;
  }
  const size_t items_before = base.items.size();
  const ItemIdentity target = identity_of(base, index);
  bool ok = false;
  const int32_t price_before = base.items[static_cast<size_t>(index)].get_field("price", &ok);
  check(ok, "等长改值: 能读到目标价格");
  base.items[static_cast<size_t>(index)].set_field("price", price_before + 100);

  // 未编辑记录的字节快照(排除目标)
  std::vector<ItemFingerprint> all_before = fingerprint(base);
  const std::vector<uint8_t> original = base.buf;
  if (!poq::GamFile::save(base, path, {}, err)) {
    std::printf("  save: %s\n", err.c_str());
    check(false, "等长改值: 保存");
    return false;
  }
  check(base.items.size() == items_before, "等长改值: 物品数量不变");
  check(base.buf.size() == original.size(), "等长改值: 文件长度不变");

  std::vector<uint8_t> on_disk;
  check(read_all(path, &on_disk), "等长改值: 能读回落盘字节");
  check(base.buf == on_disk, "等长改值: 发布状态与落盘字节一致");

  poq::GamFile reloaded;
  if (!poq::GamFile::load(path, reloaded, err)) {
    check(false, "等长改值: 重新打开");
    return false;
  }
  const int found = find_by_identity(reloaded, target);
  check(found >= 0, "等长改值: 重新打开后仍能定位目标物品");
  if (found >= 0) {
    bool fok = false;
    check(reloaded.items[static_cast<size_t>(found)].get_field("price", &fok) == price_before + 100,
          "等长改值: 读回改动后的价格");
  }

  // 未编辑记录必须逐字节保持: 按身份对齐后, 其余物品的内容与长度都不变。
  std::vector<ItemFingerprint> untouched_before;
  for (const ItemFingerprint& f : all_before)
    if (!same_identity(f.identity, target)) untouched_before.push_back(f);
  std::vector<ItemFingerprint> untouched_after;
  for (const ItemFingerprint& f : fingerprint(reloaded))
    if (!same_identity(f.identity, target)) untouched_after.push_back(f);
  const std::string diff = compare_untouched(untouched_before, untouched_after);
  check(diff.empty(),
        diff.empty() ? "等长改值: 其余物品记录逐字节未变" : "等长改值: 其余物品记录被改动");
  if (!diff.empty()) std::printf("    %s\n", diff.c_str());

  // 第二次保存(无编辑)应产生完全相同的字节, 不能重复插入
  if (!poq::GamFile::save(reloaded, path, {}, err)) {
    check(false, "等长改值: 第二次保存");
    return false;
  }
  std::vector<uint8_t> on_disk2;
  read_all(path, &on_disk2);
  check(on_disk2 == on_disk, "等长改值: 无编辑的第二次保存字节不变");
  return true;
}

/// 用例 2: 新增一条词条节点(变长), 其余记录与原有节点顺序保持。
bool case_add_node(const std::string& source, const std::wstring& dir) {
  std::printf("\n== case: 新增词条节点\n");
  std::string path;
  if (!prepare_copy(source, dir, L"pocase_addnode.gam", &path)) {
    skip("新增节点: 无法准备副本");
    return false;
  }
  poq::GamFile file;
  std::string err;
  if (!poq::GamFile::load(path, file, err)) {
    check(false, "新增节点: 加载副本");
    return false;
  }
  const int index = find_affix_item(file, /*allow_empty=*/true);
  if (index < 0) {
    skip("新增节点: 样本里没有带词条链的物品");
    return true;
  }
  poq::GamItem& item = file.items[static_cast<size_t>(index)];
  const ItemIdentity target = identity_of(file, index);
  const size_t nodes_before = item.affixes.size();
  std::vector<poq::GamItem::AffixNode> nodes = item.affixes;
  poq::GamItem::AffixNode extra;
  extra.id = 0x04;  // 耐久度: 一个普通装备词条 id
  extra.active = 1;
  extra.color = 0;
  extra.value = 3.0f;
  nodes.push_back(extra);
  if (!item.set_affixes(nodes)) {
    check(false, "新增节点: set_affixes");
    return false;
  }
  std::vector<ItemFingerprint> untouched_before;
  for (const ItemFingerprint& f : fingerprint(file))
    if (!same_identity(f.identity, target)) untouched_before.push_back(f);
  if (!poq::GamFile::save(file, path, {}, err)) {
    std::printf("  save: %s\n", err.c_str());
    check(false, "新增节点: 保存");
    return false;
  }
  std::vector<uint8_t> on_disk;
  check(read_all(path, &on_disk), "新增节点: 能读回落盘字节");
  check(file.buf == on_disk, "新增节点: 发布状态与落盘字节一致");

  poq::GamFile reloaded;
  if (!poq::GamFile::load(path, reloaded, err)) {
    check(false, "新增节点: 重新打开");
    return false;
  }
  const int found = find_by_identity(reloaded, target);
  check(found >= 0, "新增节点: 重新打开后仍能定位目标物品");
  if (found >= 0) {
    const poq::GamItem& after = reloaded.items[static_cast<size_t>(found)];
    check(after.affixes.size() == nodes_before + 1, "新增节点: 节点数 +1");
    // 原有节点必须原样保留在前, 新节点在末尾
    bool prefix_same = after.affixes.size() >= nodes_before;
    for (size_t i = 0; prefix_same && i < nodes_before; ++i)
      if (!(after.affixes[i] == nodes[static_cast<size_t>(i)])) prefix_same = false;
    check(prefix_same, "新增节点: 原有节点内容与顺序不变");
    if (after.affixes.size() == nodes_before + 1)
      check(after.affixes.back() == extra, "新增节点: 末尾就是新加的节点");
  }
  std::vector<ItemFingerprint> untouched_after;
  for (const ItemFingerprint& f : fingerprint(reloaded))
    if (!same_identity(f.identity, target)) untouched_after.push_back(f);
  const std::string diff = compare_untouched(untouched_before, untouched_after);
  check(diff.empty(),
        diff.empty() ? "新增节点: 其余物品记录逐字节未变" : "新增节点: 其余物品记录被改动");
  if (!diff.empty()) std::printf("    %s\n", diff.c_str());
  return true;
}

/// 明确建立 "1 节点" 状态再删到 0 —— 供 R2-C02/R3-C02 的 1->0 边界。
/// 旧实现直接 `set_affixes({})`, 实际路径是 N->0, 并不能证明 1->0。
/// 这里先把目标裁剪到只剩最后 1 个节点、保存重开确认确实是 1, 再删掉它确认变成 0。
bool drop_to_zero_from_one(poq::GamFile& file, const ItemIdentity& target,
                           const std::string& path) {
  const int found = find_by_identity(file, target);
  if (found < 0) return false;
  poq::GamItem& item = file.items[static_cast<size_t>(found)];
  if (item.affixes.empty()) {
    return false;
  }
  std::string err;

  // 第一步: 只保留最后 1 个节点
  if (item.affixes.size() > 1) {
    std::vector<poq::GamItem::AffixNode> one{item.affixes.back()};
    if (!item.set_affixes(one)) {
      return false;
    }
    if (!poq::GamFile::save(file, path, {}, err)) {
      std::printf("  save(one): %s\n", err.c_str());
      return false;
    }
    poq::GamFile reread;
    if (!poq::GamFile::load(path, reread, err)) {
      return false;
    }
    const int again = find_by_identity(reread, target);
    if (again < 0) {
      return false;
    }
    const size_t count = reread.items[static_cast<size_t>(again)].affixes.size();
    check(count == 1, "删除节点: 已建立只剩 1 个节点的状态");
    if (count != 1) {
      return false;
    }
    file = std::move(reread);
  } else {
    check(item.affixes.size() == 1, "删除节点: 目标本来就只有 1 个节点");
  }

  // 第二步: 删掉这唯一的一个节点
  const int one_index = find_by_identity(file, target);
  if (one_index < 0) {
    return false;
  }
  if (!file.items[static_cast<size_t>(one_index)].set_affixes({})) {
    return false;
  }
  if (!poq::GamFile::save(file, path, {}, err)) {
    std::printf("  save(0): %s\n", err.c_str());
    return false;
  }
  poq::GamFile reloaded;
  if (!poq::GamFile::load(path, reloaded, err)) return false;
  const int again = find_by_identity(reloaded, target);
  if (again < 0) return false;
  check(reloaded.items[static_cast<size_t>(again)].affixes.empty(),
        "删除节点: 1 -> 0 (从唯一节点删到 0)");
  return true;
}

/// 用例 3: 删除一条词条节点; 覆盖 "N -> N-1" 与 "1 -> 0" 两个边界。
bool case_remove_node(const std::string& source, const std::wstring& dir) {
  std::printf("\n== case: 删除词条节点\n");
  std::string path;
  if (!prepare_copy(source, dir, L"pocase_remove.gam", &path)) {
    skip("删除节点: 无法准备副本");
    return false;
  }
  poq::GamFile file;
  std::string err;
  if (!poq::GamFile::load(path, file, err)) {
    check(false, "删除节点: 加载副本");
    return false;
  }
  const int index = find_affix_item(file, /*allow_empty=*/false);
  if (index < 0) {
    skip("删除节点: 样本里没有带词条的物品");
    return true;
  }
  poq::GamItem& item = file.items[static_cast<size_t>(index)];
  const ItemIdentity target = identity_of(file, index);
  const size_t nodes_before = item.affixes.size();
  std::vector<poq::GamItem::AffixNode> nodes = item.affixes;
  nodes.pop_back();
  if (!item.set_affixes(nodes)) {
    check(false, "删除节点: set_affixes");
    return false;
  }
  std::vector<ItemFingerprint> untouched_before;
  for (const ItemFingerprint& f : fingerprint(file))
    if (!same_identity(f.identity, target)) untouched_before.push_back(f);
  if (!poq::GamFile::save(file, path, {}, err)) {
    std::printf("  save: %s\n", err.c_str());
    check(false, "删除节点: 保存");
    return false;
  }
  std::vector<uint8_t> on_disk;
  check(read_all(path, &on_disk), "删除节点: 能读回落盘字节");
  check(file.buf == on_disk, "删除节点: 发布状态与落盘字节一致");

  poq::GamFile reloaded;
  if (!poq::GamFile::load(path, reloaded, err)) {
    check(false, "删除节点: 重新打开");
    return false;
  }
  // R2-C02: 不能因为 affixes 为空就把目标排除掉 —— 1 -> 0 是合法结果。
  const int found = find_by_identity(reloaded, target);
  check(found >= 0, "删除节点: 重新打开后仍能定位目标物品");
  if (found < 0) {
    return false;
  }
  if (found >= 0) {
    const poq::GamItem& after = reloaded.items[static_cast<size_t>(found)];
    check(after.has_affixes, "删除节点: 词条链结构仍在");
    check(after.affixes.size() == nodes_before - 1, "删除节点: 节点数 -1(含 1->0)");
    bool prefix_same = after.affixes.size() <= nodes_before - 1;
    for (size_t i = 0; prefix_same && i < after.affixes.size(); ++i)
      if (!(after.affixes[i] == nodes[i])) prefix_same = false;
    check(prefix_same, "删除节点: 剩余节点内容与顺序不变");
  }
  std::vector<ItemFingerprint> untouched_after;
  for (const ItemFingerprint& f : fingerprint(reloaded))
    if (!same_identity(f.identity, target)) untouched_after.push_back(f);
  const std::string diff = compare_untouched(untouched_before, untouched_after);
  check(diff.empty(),
        diff.empty() ? "删除节点: 其余物品记录逐字节未变" : "删除节点: 其余物品记录被改动");
  if (!diff.empty()) std::printf("    %s\n", diff.c_str());

  // 边界: 再把剩下的节点删到 0(R2-C02 要求的 1->0 覆盖)
  if (nodes_before == 1) {
    check(reloaded.items[static_cast<size_t>(found)].affixes.empty(), "删除节点: 1->0 边界");
  } else {
    check(drop_to_zero_from_one(reloaded, target, path), "删除节点: 1->0 边界");
  }
  return true;
}

/// 用例 4: 清空词条。断言目标的词条数确实为 0(按身份定位, 不靠别名)。
bool case_clear_nodes(const std::string& source, const std::wstring& dir) {
  std::printf("\n== case: 清空词条\n");
  std::string path;
  if (!prepare_copy(source, dir, L"pocase_clear.gam", &path)) {
    skip("清空词条: 无法准备副本");
    return false;
  }
  poq::GamFile file;
  std::string err;
  if (!poq::GamFile::load(path, file, err)) {
    check(false, "清空词条: 加载副本");
    return false;
  }
  const int index = find_affix_item(file, /*allow_empty=*/false);
  if (index < 0) {
    skip("清空词条: 样本里没有带词条的物品");
    return true;
  }
  poq::GamItem& item = file.items[static_cast<size_t>(index)];
  const ItemIdentity target = identity_of(file, index);
  if (!item.set_affixes({})) {
    check(false, "清空词条: set_affixes");
    return false;
  }
  if (!poq::GamFile::save(file, path, {}, err)) {
    std::printf("  save: %s\n", err.c_str());
    check(false, "清空词条: 保存");
    return false;
  }
  poq::GamFile reloaded;
  if (!poq::GamFile::load(path, reloaded, err)) {
    check(false, "清空词条: 重新打开");
    return false;
  }
  const int found = find_by_identity(reloaded, target);
  check(found >= 0, "清空词条: 物品仍在");
  if (found >= 0) {
    const poq::GamItem& after = reloaded.items[static_cast<size_t>(found)];
    check(after.affixes.empty(), "清空词条: 目标词条数确实为 0");
    check(after.has_affixes, "清空词条: 词条链结构仍在");
  }
  return true;
}

/// 用例 5: 按 UI 的真实入口新增一件物品。
/// UI 会先把 is_new=true 的物品 push 进 items 与容器, 再由 save(added) 插入。
bool case_add_item(const std::string& source, const std::wstring& dir) {
  std::printf("\n== case: 复制新增物品(按 UI 入口)\n");
  std::string path;
  if (!prepare_copy(source, dir, L"pocase_additem.gam", &path)) {
    skip("新增物品: 无法准备副本");
    return false;
  }
  poq::GamFile file;
  std::string err;
  if (!poq::GamFile::load(path, file, err)) {
    check(false, "新增物品: 加载副本");
    return false;
  }
  if (file.containers.empty() || file.items.empty()) {
    skip("新增物品: 样本容器或物品不足");
    return true;
  }
  const size_t items_before = file.items.size();
  const int template_index = find_affix_item(file, /*allow_empty=*/true);
  if (template_index < 0) {
    skip("新增物品: 找不到可作为模板的物品");
    return true;
  }

  // 目标容器: 优先挑首容器(覆盖 c.first 分支), 但要求它的插入锚点有效
  // (insert_pos > insert_cnt_off)。首容器在部分样本里 gstat 为空, 锚点不成立,
  // 这时退回第一个锚点有效的容器, 并显式记录本次覆盖的是哪种分支。
  int container_index = -1;
  bool covers_first_branch = false;
  for (size_t c = 0; c < file.containers.size(); ++c) {
    const poq::GamContainer& candidate = file.containers[c];
    if (candidate.insert_pos == 0 || candidate.insert_cnt_off >= candidate.insert_pos) continue;
    if (candidate.first) {
      container_index = static_cast<int>(c);
      covers_first_branch = true;
      break;
    }
    if (container_index < 0) container_index = static_cast<int>(c);
  }
  if (container_index < 0) {
    skip("新增物品: 样本里没有可插入的容器锚点");
    return true;
  }
  std::printf("  (目标容器 %d%s)\n", container_index, covers_first_branch ? ", 首容器分支" : "");
  poq::GamItem fresh = file.items[static_cast<size_t>(template_index)];
  fresh.is_new = true;
  fresh.pos = 0;
  fresh.rec_end = 0;
  fresh.dirty = false;
  const auto& original_container = file.containers[static_cast<size_t>(container_index)];
  const size_t container_items_before = original_container.item_idx.size();
  const size_t insertion_offset = original_container.insert_pos;
  const auto untouched_before = fingerprint(file);
  const auto expected_content = fresh.content;
  const int new_index = static_cast<int>(file.items.size());
  file.items.push_back(std::move(fresh));
  file.containers[static_cast<size_t>(container_index)].item_idx.push_back(new_index);

  std::vector<std::pair<int, std::vector<uint8_t>>> added;
  added.emplace_back(container_index, std::vector<uint8_t>());
  {
    std::vector<uint8_t> record;
    if (!poq::GamItem::build_record(file.items[static_cast<size_t>(new_index)], record)) {
      check(false, "新增物品: 构建记录");
      return false;
    }
    added.back().second = std::move(record);
  }

  check(file.items.back().is_new, "新增物品: 保存前目标带有 is_new 标记");

  if (!poq::GamFile::save(file, path, added, err)) {
    std::printf("  save: %s\n", err.c_str());
    check(false, "新增物品: 保存");
    return false;
  }
  check(file.items.size() == items_before + 1, "新增物品: 发布状态物品数 +1");
  std::vector<uint8_t> on_disk;
  check(read_all(path, &on_disk), "新增物品: 能读回落盘字节");
  check(file.buf == on_disk, "新增物品: 发布状态与落盘字节一致");
  bool any_new_after = false;
  for (const poq::GamItem& candidate : file.items)
    if (candidate.is_new) any_new_after = true;
  check(!any_new_after, "新增物品: 发布状态没有残留 is_new");

  poq::GamFile reloaded;
  if (!poq::GamFile::load(path, reloaded, err)) {
    check(false, "新增物品: 重新打开");
    return false;
  }
  check(reloaded.items.size() == items_before + 1, "新增物品: 重新打开后物品数 +1");
  if (static_cast<size_t>(container_index) >= reloaded.containers.size()) {
    check(false, "新增物品: 目标容器仍然存在");
    return false;
  }
  const auto& container_items = reloaded.containers[static_cast<size_t>(container_index)].item_idx;
  check(container_items.size() == container_items_before + 1, "新增物品: 目标容器物品数量 +1");
  const auto inserted =
      std::find_if(container_items.begin(), container_items.end(), [&](int index) {
        const auto& item = reloaded.items[static_cast<size_t>(index)];
        return item.pos == insertion_offset && item.content == expected_content;
      });
  check(inserted != container_items.end(), "新增物品: 插入锚点有完整的目标记录");
  if (inserted == container_items.end()) {
    return false;
  }
  const std::string diff = compare_untouched(untouched_before, fingerprint(reloaded, *inserted));
  check(diff.empty(), "新增物品: 其余记录的数量、顺序和字节未变");
  if (!diff.empty()) {
    std::printf("    %s\n", diff.c_str());
  }

  // 第二次保存不应再插一件
  if (!poq::GamFile::save(reloaded, path, {}, err)) {
    check(false, "新增物品: 第二次保存");
    return false;
  }
  poq::GamFile again;
  if (!poq::GamFile::load(path, again, err)) {
    check(false, "新增物品: 第二次保存后重开");
    return false;
  }
  check(again.items.size() == items_before + 1, "新增物品: 第二次保存未重复插入");
  return true;
}

bool same_layout(const poq::GamFile& before, const poq::GamFile& after) {
  return before.dataoff == after.dataoff && before.cont_len == after.cont_len &&
         before.length_echo_starts == after.length_echo_starts &&
         std::equal(before.containers.begin(), before.containers.end(), after.containers.begin(),
                    after.containers.end(),
                    [](const auto& original, const auto& current) {
                      return original.alias == current.alias && original.start == current.start &&
                             original.end == current.end && original.item_idx == current.item_idx &&
                             original.insert_pos == current.insert_pos &&
                             original.insert_cnt_off == current.insert_cnt_off &&
                             original.gstat == current.gstat;
                    }) &&
         std::equal(before.items.begin(), before.items.end(), after.items.begin(),
                    after.items.end(), [](const auto& original, const auto& current) {
                      return original.pos == current.pos && original.rec_end == current.rec_end &&
                             original.cnt_off == current.cnt_off && original.len == current.len;
                    });
}

void verify_failed_save(const poq::GamFile& pending, const poq::GamFile& current,
                        const std::string& path) {
  std::vector<uint8_t> on_disk;
  check(read_all(path, &on_disk) && on_disk == pending.buf, "保存失败: 原档字节未变");
  check(current.buf == pending.buf && same_layout(pending, current), "保存失败: 场景与索引未变");
  const bool pending_matches =
      std::equal(pending.items.begin(), pending.items.end(), current.items.begin(),
                 current.items.end(), [](const auto& original, const auto& actual) {
                   return original.content == actual.content && original.dirty == actual.dirty &&
                          original.is_new == actual.is_new && original.removed == actual.removed;
                 });
  check(pending_matches, "保存失败: 待保存记录和编辑标记完整保留");
  const std::wstring temp = poq::mem_detail::utf8_to_wide(path) + L".gamtmp";
  check(::GetFileAttributesW(temp.c_str()) == INVALID_FILE_ATTRIBUTES, "保存失败: 已清理临时文件");
}

void save_while_locked(poq::GamFile& file, const std::string& path, const char* description) {
  const std::wstring wide = poq::mem_detail::utf8_to_wide(path);
  const HANDLE lock = ::CreateFileW(wide.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
  if (lock == INVALID_HANDLE_VALUE) {
    skip("替换失败: 无法独占目标文件");
    return;
  }
  const poq::GamFile pending = file;
  std::string err;
  const bool saved = poq::GamFile::save(file, path, {}, err);
  ::CloseHandle(lock);
  check(!saved && err.find("替换源文件失败") != std::string::npos, description);
  verify_failed_save(pending, file, path);
}

void case_save_failure(const std::string& source, const std::wstring& dir) {
  std::printf("\n== case: 替换失败与重试\n");
  std::string path;
  if (!prepare_copy(source, dir, L"pocase_locked.gam", &path)) {
    skip("替换失败: 无法准备副本");
    return;
  }
  poq::GamFile file;
  std::string err;
  if (!poq::GamFile::load(path, file, err)) {
    check(false, "替换失败: 加载副本");
    return;
  }
  const int index = find_affix_item(file, /*allow_empty=*/false);
  if (index < 0) {
    skip("替换失败: 样本里没有带词条的物品");
    return;
  }
  const size_t item_index = static_cast<size_t>(index);
  const ItemIdentity target = identity_of(file, index);
  const size_t items_before = file.items.size();
  const size_t original_file_size = file.buf.size();
  bool has_price = false;
  const int64_t price_after =
      static_cast<int64_t>(file.items[item_index].get_field("price", &has_price)) + 55;
  if (!has_price || !file.items[item_index].set_field("price", price_after)) {
    check(false, "替换失败: 准备等长编辑");
    return;
  }
  save_while_locked(file, path, "替换失败(等长): 已到达文件替换并失败");

  auto grown = file.items[item_index].affixes;
  poq::GamItem::AffixNode extra;
  extra.id = 0x04;
  extra.value = 9.0f;
  grown.push_back(extra);
  if (!file.items[item_index].set_affixes(grown) ||
      file.items[item_index].content.size() <= file.items[item_index].len) {
    check(false, "替换失败: 准备真实变长编辑");
    return;
  }
  save_while_locked(file, path, "替换失败(变长): 已到达文件替换并失败");

  poq::SaveFileWriteOps short_write;
  short_write.write = [](const void* data, size_t element_size, size_t count, FILE* stream) {
    return std::fwrite(data, element_size, count / 2, stream);
  };
  poq::SaveFileWriteOps close_failure;
  close_failure.close = [](FILE* stream) {
    std::fclose(stream);
    return EOF;
  };
  const poq::GamFile pending = file;
  const std::pair<const char*, poq::SaveFileWriteOps> failures[] = {
      {"GAM 短写返回失败", short_write},
      {"GAM 关闭失败返回失败", close_failure},
  };
  for (const auto& [description, ops] : failures) {
    const bool saved = poq::gamfile_detail::save_with_write_ops(file, path, {}, err, ops);
    check(!saved && err.find("写入临时文件失败") != std::string::npos, description);
    verify_failed_save(pending, file, path);
  }

  if (!poq::GamFile::save(file, path, {}, err)) {
    std::printf("  retry: %s\n", err.c_str());
    check(false, "替换失败: 解除占用后重试成功");
    return;
  }
  poq::GamFile reloaded;
  if (!poq::GamFile::load(path, reloaded, err)) {
    check(false, "替换失败: 重试后重新打开");
    return;
  }
  const int found = find_by_identity(reloaded, target);
  check(found >= 0, "替换失败: 重试后仍能定位目标物品");
  if (found >= 0) {
    const auto& item = reloaded.items[static_cast<size_t>(found)];
    const int32_t reloaded_price = item.get_field("price", &has_price);
    check(has_price && reloaded_price == static_cast<int32_t>(price_after), "重试: 价格已写入");
    check(item.affixes == grown, "重试: 节点内容、顺序与新增次数正确");
  }
  check(reloaded.items.size() == items_before, "重试: 物品总数未变");
  check(reloaded.buf.size() == original_file_size + poq::save_affix::kNodeSize,
        "重试: 落盘文件增加一个节点的 44 字节");
  std::vector<uint8_t> saved_again;
  check(poq::GamFile::save(file, path, {}, err) && read_all(path, &saved_again) &&
            saved_again == reloaded.buf,
        "重试: 用已发布状态再次保存, 字节未变");
}

void case_affix_layout_compatibility(const std::string& source, const std::wstring& dir) {
  std::printf("\n== case: C1 词条保存布局\n");
  std::string path;
  if (!prepare_copy(source, dir, L"pocase_compat.gam", &path)) {
    skip("C1: 无法准备副本");
    return;
  }
  poq::GamFile original;
  std::string err;
  if (!poq::GamFile::load(path, original, err)) {
    check(false, "C1: 加载副本");
    return;
  }
  const auto target =
      std::find_if(original.items.begin(), original.items.end(), [](const auto& item) {
        return item.has_affixes && !item.affixes.empty() && !item.get_g_info().empty();
      });
  if (target == original.items.end()) {
    skip("C1: 样本没有同时带词条和 G_Info 的物品");
    return;
  }
  const int target_index = static_cast<int>(target - original.items.begin());
  const ItemIdentity identity = identity_of(original, target_index);
  const auto untouched = fingerprint(original, target_index);
  const auto original_text = target->get_g_info();
  enum class Edit { ChangeValue, RemoveOne, Clear };
  for (Edit edit : {Edit::ChangeValue, Edit::RemoveOne, Edit::Clear}) {
    poq::GamFile file = original;
    auto& item = file.items[static_cast<size_t>(target_index)];
    auto nodes = item.affixes;
    const char* edit_label = nullptr;
    bool edited = false;
    switch (edit) {
      case Edit::ChangeValue:
        edit_label = "等长改值";
        nodes.front().value = nodes.front().value == 19.75f ? 21.75f : 19.75f;
        edited = item.patch_affixes(nodes);
        break;
      case Edit::RemoveOne:
        edit_label = "删除一条";
        nodes.pop_back();
        edited = item.set_affixes(nodes);
        break;
      case Edit::Clear:
        edit_label = "清空";
        nodes.clear();
        edited = item.set_affixes(nodes);
        break;
    }
    if (!edited || !poq::GamFile::save(file, path, {}, err)) {
      std::printf("  %s: %s\n", edit_label, err.c_str());
      check(false, "C1: 修改并保存");
      return;
    }
    poq::GamFile reloaded;
    if (!poq::GamFile::load(path, reloaded, err)) {
      check(false, "C1: 冷重开");
      return;
    }
    const int found = find_by_identity(reloaded, identity);
    if (found < 0) {
      check(false, "C1: 冷重开后定位原物品");
      return;
    }
    const auto& saved = reloaded.items[static_cast<size_t>(found)];
    const size_t removed_bytes =
        (target->affixes.size() - nodes.size()) * poq::save_affix::kNodeSize;
    const auto saved_text = saved.get_g_info();
    std::printf("  %s: G_Info %zu -> %zu, 文件 %zu -> %zu, 首容器 %u -> %u\n", edit_label,
                original_text.size(), saved_text.size(), original.buf.size(), reloaded.buf.size(),
                original.cont_len, reloaded.cont_len);
    check(saved.has_affixes && saved.affixes == nodes, "C1: 落盘词条内容和顺序正确");
    check(saved_text == original_text + std::string(removed_bytes, ' '),
          "C1: G_Info 原始 GBK 文本及补齐字节符合当前规则");
    if (edit == Edit::ChangeValue) {
      auto normalized = saved.content;
      const size_t value_offset = target->content.size() - target->affix_tail + 4 + 0x1c;
      const bool changed =
          normalized.size() == target->content.size() && normalized != target->content;
      if (changed) {
        std::memcpy(normalized.data() + value_offset, target->content.data() + value_offset, 4);
      }
      check(changed && normalized == target->content, "C1: 等长改值只有目标节点值的字节变化");
    }
    check(reloaded.buf.size() == original.buf.size() && same_layout(original, reloaded),
          "C1: 容器长度、插入锚点及后续物品偏移保持");
    check(compare_untouched(untouched, fingerprint(reloaded, found)).empty(),
          "C1: 其他物品记录逐字节保持");
  }
}

void put_fixture_word(std::vector<uint8_t>& bytes, size_t offset, uint32_t word,
                      uint8_t key = 0x59) {
  for (size_t byte_index = 0; byte_index < 4; ++byte_index) {
    bytes[offset + byte_index] =
        static_cast<uint8_t>(word >> (8 * byte_index)) ^ static_cast<uint8_t>(key + byte_index);
  }
}

std::vector<uint8_t> fixture_record(const std::string& alias, int32_t price,
                                    size_t payload_length = 0x180) {
  poq::GamItem item;
  item.content.resize(payload_length);
  const uint32_t alias_length = (static_cast<uint32_t>(alias.size()) + 1) ^ 0xAAABACADu;
  std::memcpy(item.content.data() + 4, &alias_length, 4);
  for (size_t character = 0; character <= alias.size(); ++character) {
    const auto key = static_cast<uint8_t>(alias.size() - 0x56 - character);
    item.content[8 + character] = static_cast<uint8_t>(alias[character]) ^ key;
  }
  item.aend = 8 + alias.size() + 1;
  item.set_field("price", price);
  item.set_field("f_124", 7);
  std::vector<uint8_t> record;
  poq::GamItem::build_record(item, record);
  return record;
}

std::vector<uint8_t> fixture_group(const std::string& alias,
                                   std::initializer_list<std::vector<uint8_t>> children,
                                   size_t payload_length = 0x180) {
  auto group = fixture_record(alias, 0, payload_length);
  group.resize(group.size() - 4);  // End of the group's count word, before its children.
  put_fixture_word(group, group.size() - 4, static_cast<uint32_t>(children.size()));
  for (const auto& child : children) {
    group.insert(group.end(), child.begin(), child.end());
  }
  group.resize(group.size() + 4);
  put_fixture_word(group, group.size() - 4, static_cast<uint32_t>(group.size()));
  return group;
}

std::vector<uint8_t> fixture_with_two_roots(const std::vector<uint8_t>& first,
                                            const std::vector<uint8_t>& second) {
  constexpr uint32_t kDataOffset = 0x80;
  std::vector<uint8_t> bytes(kDataOffset);
  std::memcpy(bytes.data(), "EASYRPG", 7);
  put_fixture_word(bytes, 0x50, kDataOffset, 0x5d);
  put_fixture_word(bytes, 0x5c, static_cast<uint32_t>(first.size()), 0x61);
  bytes.insert(bytes.end(), first.begin(), first.end());
  bytes.insert(bytes.end(), second.begin(), second.end());
  return bytes;
}

// Measure the tightly packed fixture by counting children, independently of its length echo.
std::optional<size_t> measure_fixture_end(const std::vector<uint8_t>& bytes, size_t start,
                                          unsigned depth = 0) {
  if (depth > 8 || start > bytes.size() || bytes.size() - start < 12) {
    return std::nullopt;
  }
  const uint32_t payload_length = poq::GamFile::x59_dw(bytes, start);
  if (payload_length > bytes.size() - start - 12) {
    return std::nullopt;
  }
  const size_t count_offset = start + 4 + payload_length;
  const uint32_t count = poq::GamFile::x59_dw(bytes, count_offset);
  if (count > 600) {
    return std::nullopt;
  }
  size_t cursor = count_offset + 4;
  for (uint32_t child_index = 0; child_index < count; ++child_index) {
    const auto child_end = measure_fixture_end(bytes, cursor, depth + 1);
    if (!child_end) {
      return std::nullopt;
    }
    cursor = *child_end;
  }
  if (bytes.size() - cursor < 4) {
    return std::nullopt;
  }
  return cursor + 4;
}

void check_fixture_echo(const std::vector<uint8_t>& bytes, size_t start, size_t expected_length,
                        const char* description) {
  const auto end = measure_fixture_end(bytes, start);
  if (!end) {
    check(false, description);
    return;
  }
  const size_t actual_length = *end - start;
  const uint32_t echo = poq::GamFile::x59_dw(bytes, *end - 4);
  std::printf("  根或子组 @%zu: 子记录计算 %zu, 尾字段 %u, 预期 %zu\n", start, actual_length, echo,
              expected_length);
  check(actual_length == expected_length && echo == actual_length, description);
}

std::vector<int32_t> container_prices(const poq::GamFile& file, size_t container_index) {
  std::vector<int32_t> prices;
  if (container_index < file.containers.size()) {
    for (int item_index : file.containers[container_index].item_idx) {
      bool valid = false;
      const int32_t price = file.items[static_cast<size_t>(item_index)].get_field("price", &valid);
      if (!valid) {
        return {};
      }
      prices.push_back(price);
    }
  }
  return prices;
}

void case_duplicate_selection_and_insertions(const std::string& source, const std::wstring& dir) {
  std::printf("\n== case: 同名同格物品、首容器与多容器写入\n");
  std::string path;
  if (!prepare_copy(source, dir, L"pocase_selection.gam", &path)) {
    skip("同名同格物品: 无法准备副本");
    return;
  }
  poq::GamFile original;
  original.buf = fixture_with_two_roots(
      fixture_group("first_scene",
                    {fixture_record("repeat_item", 101), fixture_record("repeat_item", 102),
                     fixture_record("repeat_item", 103)}),
      fixture_group("second_scene",
                    {fixture_record("repeat_item", 201), fixture_record("repeat_item", 202)}));

  std::string err;
  if (!poq::gamfile_detail::parse_loaded(original, path, err) || original.containers.size() != 3 ||
      container_prices(original, 1) != std::vector<int32_t>{101, 102, 103} ||
      container_prices(original, 2) != std::vector<int32_t>{201, 202}) {
    check(false, "同名同格物品: 解析两个测试容器");
    return;
  }
  const auto identities = build_identities(original);
  const auto& first = identities[0];
  const auto& second = identities[1];
  check(first.alias == second.alias && first.has_slot && second.has_slot &&
            first.slot == second.slot && first.container == second.container &&
            !same_identity(first, second),
        "同名同格物品: 同容器内的重复记录可单独比对");

  poq::GamFile edited = original;
  const auto stable_selection = poq::remember_gam_selection(edited, 1, 1);
  poq::GamFile reloaded;
  if (!edited.items[1].set_field("price", 112) || !poq::GamFile::save(edited, path, {}, err) ||
      !poq::GamFile::load(path, reloaded, err)) {
    check(false, "同名同格物品: 等长保存并重开");
    return;
  }
  check(poq::restore_gam_selection(edited, &reloaded, 1, stable_selection) == 1,
        "同名同格物品: 等长保存后续选原记录");
  check(poq::restore_gam_selection(edited, nullptr, 1, stable_selection) == -1,
        "同名同格物品: 重载失败取消选择");
  const auto untouched = fingerprint(original, 1);
  auto actual = fingerprint(reloaded, 1);
  const bool unchanged = !actual.empty() && compare_untouched(untouched, actual).empty();
  check(unchanged, "同名同格物品: 其他重复记录逐字节保持");
  if (!unchanged) {
    return;
  }
  actual.pop_back();
  check(!compare_untouched(untouched, actual).empty(), "反例: 丢失未编辑尾项会报错");
  actual = untouched;
  actual.front().content.front() ^= 1;
  check(!compare_untouched(untouched, actual).empty(), "反例: 重复记录字节被改会报错");

  edited = original;
  edited.items[0].removed = true;
  const auto deleted_selection = poq::remember_gam_selection(edited, 1, 1);
  if (!poq::GamFile::save(edited, path, {}, err) || !poq::GamFile::load(path, reloaded, err)) {
    check(false, "同名同格物品: 删除前序物品并重开");
    return;
  }
  check(container_prices(reloaded, 1) == std::vector<int32_t>{102, 103} &&
            poq::restore_gam_selection(edited, &reloaded, 1, deleted_selection) == -1,
        "同名同格物品: 删除前序记录后清除选择");

  edited = original;
  std::vector<std::pair<int, std::vector<uint8_t>>> added;
  int selected_new = -1;
  for (int container_index : {1, 2}) {
    auto record = fixture_record("repeat_item", 100 * container_index + 9);
    poq::GamItem new_item;
    if (!poq::GamItem::parse_record(record, new_item)) {
      check(false, "多容器: 构建同名同格的新增记录");
      return;
    }
    new_item.is_new = true;
    const int new_index = static_cast<int>(edited.items.size());
    edited.items.push_back(std::move(new_item));
    edited.containers[static_cast<size_t>(container_index)].item_idx.push_back(new_index);
    added.emplace_back(container_index, std::move(record));
    if (container_index == 1) {
      selected_new = new_index;
    }
  }
  // A new record discarded in the UI has no on-disk position to delete.
  edited.items.push_back(edited.items.back());
  edited.items.back().removed = true;
  const auto inserted_selection = poq::remember_gam_selection(edited, 1, selected_new);
  if (!poq::GamFile::save(edited, path, added, err) || !poq::GamFile::load(path, reloaded, err)) {
    std::printf("  save: %s\n", err.c_str());
    check(false, "多容器: 保存并重开");
    return;
  }
  check(container_prices(reloaded, 1) == std::vector<int32_t>{101, 102, 103, 109} &&
            container_prices(reloaded, 2) == std::vector<int32_t>{201, 202, 209},
        "多容器: 两件新增物品分别落入目标容器, 取消新增未写盘");
  const size_t expected_first_length = original.cont_len + added.front().second.size();
  const size_t original_second_start = original.dataoff + original.cont_len;
  const size_t expected_second_length =
      original.buf.size() - original_second_start + added.back().second.size();
  check(reloaded.cont_len == expected_first_length, "首容器: 头部长度已更新");
  check_fixture_echo(reloaded.buf, original.dataoff, expected_first_length,
                     "首容器: 实际总长与尾字段一致");
  check_fixture_echo(reloaded.buf, original.dataoff + expected_first_length, expected_second_length,
                     "非首容器: 实际总长与尾字段一致");
  check(poq::restore_gam_selection(edited, &reloaded, 1, inserted_selection) == -1,
        "同名同格物品: 复制到前面的容器后清除选择");
  check(poq::GamFile::save(edited, path, {}, err) && edited.buf == reloaded.buf,
        "多容器: 再次保存保持原字节");
}

void case_nested_length_echoes(const std::string& source, const std::wstring& dir) {
  std::printf("\n== case: 变长后向多容器插入, 更新嵌套长度\n");
  std::string path;
  if (!prepare_copy(source, dir, L"pocase_nested_insert.gam", &path)) {
    skip("嵌套容器: 无法准备副本");
    return;
  }

  constexpr uint32_t kLegacyTrailer = 0x9abc0123u;
  auto first = fixture_group(
      "first_scene", {fixture_record("repeat_item", 101), fixture_record("repeat_item", 102)});
  put_fixture_word(first, first.size() - 4, kLegacyTrailer);
  const auto inner = fixture_group(
      "inner_group", {fixture_record("repeat_item", 201), fixture_record("repeat_item", 202)});
  auto legacy = fixture_group("legacy_group", {inner});
  put_fixture_word(legacy, legacy.size() - 4, kLegacyTrailer);
  const auto parent = fixture_group("outer_group", {legacy});
  const auto second = fixture_group("second_scene", {fixture_record("repeat_item", 200), parent});
  const size_t original_parent_offset = second.size() - parent.size() - 4;
  const size_t original_legacy_offset = parent.size() - legacy.size() - 4;
  const size_t original_inner_offset = legacy.size() - inner.size() - 4;

  poq::GamFile file;
  file.buf = fixture_with_two_roots(first, second);
  // Trailing bytes after the root remain outside its stored total length.
  const std::vector<uint8_t> trailing_bytes{0xfd, 0xfe, 0xff, 0xfd, 0xfe, 0xff};
  file.buf.insert(file.buf.end(), trailing_bytes.begin(), trailing_bytes.end());
  std::string err;
  if (!poq::gamfile_detail::parse_loaded(file, path, err) || file.containers.size() != 3 ||
      container_prices(file, 1) != std::vector<int32_t>{101, 102} ||
      container_prices(file, 2) != std::vector<int32_t>{200, 201, 202}) {
    check(false, "嵌套容器: 解析带非长度尾字段和嵌套子组的样本");
    return;
  }
  if (!file.items[0].set_alias("repeat_item_first_grows") ||
      !file.items[3].set_alias("repeat_item_nested_grows") ||
      file.items[0].content.size() <= file.items[0].len ||
      file.items[3].content.size() <= file.items[3].len) {
    check(false, "嵌套容器: 准备两处变长记录");
    return;
  }
  const size_t first_growth = file.items[0].content.size() - file.items[0].len;
  const size_t inner_growth = file.items[3].content.size() - file.items[3].len;
  const std::vector<std::pair<int, std::vector<uint8_t>>> inserted{
      {1, fixture_record("repeat_item", 109)},
      {2, fixture_record("repeat_item", 209)},
      {2, fixture_record("repeat_item", 210)},
  };
  const size_t first_length = first.size() + first_growth + inserted[0].second.size();
  const size_t nested_growth = inner_growth + inserted[1].second.size() + inserted[2].second.size();
  poq::GamFile reloaded;
  if (!poq::GamFile::save(file, path, inserted, err) || !poq::GamFile::load(path, reloaded, err)) {
    std::printf("  save/reload: %s\n", err.c_str());
    check(false, "嵌套容器: 写盘并重开");
    return;
  }
  check(container_prices(reloaded, 1) == std::vector<int32_t>{101, 102, 109} &&
            container_prices(reloaded, 2) == std::vector<int32_t>{200, 201, 202, 210, 209},
        "嵌套容器: 变长后两个容器均收到对应物品, 保留既有同锚点写盘顺序");
  const auto actual_first_end = measure_fixture_end(reloaded.buf, reloaded.dataoff);
  check(actual_first_end && *actual_first_end == reloaded.dataoff + first_length &&
            reloaded.cont_len == first_length &&
            poq::GamFile::x59_dw(reloaded.buf, *actual_first_end - 4) == kLegacyTrailer,
        "首容器: 头部随长度更新, 原有非长度尾字段保持原值");
  const size_t second_start = reloaded.dataoff + first_length;
  const size_t parent_start = second_start + original_parent_offset;
  const size_t legacy_start = parent_start + original_legacy_offset;
  const size_t inner_start = legacy_start + original_inner_offset;
  check_fixture_echo(reloaded.buf, inner_start, inner.size() + nested_growth,
                     "子组: 记录变长及两件插入都计入尾部长度");
  const auto actual_legacy_end = measure_fixture_end(reloaded.buf, legacy_start);
  check(actual_legacy_end && *actual_legacy_end == legacy_start + legacy.size() + nested_growth &&
            poq::GamFile::x59_dw(reloaded.buf, *actual_legacy_end - 4) == kLegacyTrailer,
        "子组: 非长度尾字段保持原值, 后续祖先长度仍可识别");
  check_fixture_echo(reloaded.buf, parent_start, parent.size() + nested_growth,
                     "中间祖先: 实际总长与尾字段一致");
  check_fixture_echo(reloaded.buf, second_start, second.size() + nested_growth,
                     "非首根: 实际总长与尾字段一致");
  check(
      reloaded.buf.size() == second_start + second.size() + nested_growth + trailing_bytes.size() &&
          std::equal(trailing_bytes.rbegin(), trailing_bytes.rend(), reloaded.buf.rbegin()),
      "嵌套容器: 根后的数据未被计入根长度或覆盖");
  std::vector<uint8_t> saved_again;
  check(poq::GamFile::save(file, path, {}, err) && read_all(path, &saved_again) &&
            saved_again == reloaded.buf,
        "嵌套容器: 发布状态无编辑再存, 落盘字节一致");

  // The range was verified when loaded. A corrupted candidate must not reach disk.
  const auto second_end = measure_fixture_end(reloaded.buf, second_start);
  if (!second_end) {
    check(false, "反例: 定位非首根的尾字段");
    return;
  }
  put_fixture_word(reloaded.buf, *second_end - 4, static_cast<uint32_t>(second.size()));
  std::vector<uint8_t> after_failure;
  check(!poq::GamFile::save(reloaded, path, {}, err) &&
            err.find("容器尾部长度不符") != std::string::npos && read_all(path, &after_failure) &&
            after_failure == saved_again,
        "反例: 已确认的根长度失配在写盘前被拒绝, 磁盘字节未变");
}

void case_trailerless_first_group(const std::string& source, const std::wstring& dir) {
  std::printf("\n== case: 首组无尾字段, 下一根的 payload 长度与候选尾字段重合\n");
  std::string path;
  if (!prepare_copy(source, dir, L"pocase_first_boundary.gam", &path)) {
    skip("首容器边界: 无法准备副本");
    return;
  }

  auto first = fixture_group("first_scene", {fixture_record("repeat_item", 101)});
  const size_t coincident_payload = first.size();
  first.resize(first.size() - 4);
  const auto second =
      fixture_group("second_scene", {fixture_record("repeat_item", 201)}, coincident_payload);
  poq::GamFile file;
  file.buf = fixture_with_two_roots(first, second);
  std::string err;
  if (!poq::gamfile_detail::parse_loaded(file, path, err) || file.containers.size() != 3 ||
      container_prices(file, 1) != std::vector<int32_t>{101} ||
      container_prices(file, 2) != std::vector<int32_t>{201}) {
    check(false, "首容器边界: 下一根仍可解析");
    return;
  }
  const std::vector<std::pair<int, std::vector<uint8_t>>> inserted{
      {1, fixture_record("repeat_item", 109)}};
  const size_t first_length = first.size() + inserted.front().second.size();
  poq::GamFile reloaded;
  if (!poq::GamFile::save(file, path, inserted, err) || !poq::GamFile::load(path, reloaded, err)) {
    std::printf("  save/reload: %s\n", err.c_str());
    check(false, "首容器边界: 写盘并重开");
    return;
  }
  check(reloaded.cont_len == first_length &&
            container_prices(reloaded, 1) == std::vector<int32_t>{101, 109} &&
            reloaded.containers.size() == 3 &&
            reloaded.containers[2].start == reloaded.dataoff + first_length &&
            container_prices(reloaded, 2) == std::vector<int32_t>{201},
        "首容器边界: 尾部追加计入首容器头长度, 下一根仍在正确位置");
  check(reloaded.buf.size() == reloaded.dataoff + first_length + second.size() &&
            std::equal(second.rbegin(), second.rend(), reloaded.buf.rbegin()),
        "首容器边界: 下一根的全部字节保持");
}

/// R2-C01: 源样本保护自检 —— 输出路径与源文件同名时必须拒绝, 且源文件仍在。
bool self_check_source_protection(const std::string& source) {
  std::printf("\n== self-check: 源样本保护\n");
  std::vector<uint8_t> before;
  if (!read_all(source, &before)) {
    std::printf("  [ERR] 无法读取源样本: %s\n", source.c_str());
    return false;
  }
  const std::wstring wide_source = poq::mem_detail::utf8_to_wide(source);
  const size_t slash = wide_source.find_last_of(L"\\/");
  const std::wstring dir = slash == std::wstring::npos ? L"" : wide_source.substr(0, slash);
  const std::wstring name =
      slash == std::wstring::npos ? wide_source : wide_source.substr(slash + 1);
  std::string copy_path;
  const bool copied = prepare_copy(source, dir, name.c_str(), &copy_path);
  check(!copied, "源与目标同路径时拒绝复制");
  std::vector<uint8_t> after;
  check(read_all(source, &after), "拒绝后源文件仍可读");
  check(after == before, "拒绝后源文件字节未变");
  return g_failures == 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::printf(
        "GamSaveRt —— GAM 保存路径离线回归\n"
        "用法: GamSaveRt.exe <gam 样本> <测试目录>\n"
        "      GamSaveRt.exe --self-check <gam 样本>\n"
        "源样本只读; 所有写入都在测试目录下的副本上执行。\n"
        "退出码: 0=全部通过, 1=有失败, 2=通过但没有完整覆盖(存在跳过项)\n");
    return 2;
  }
  const std::string first = argv[1];
  if (first == "--self-check") {
    if (argc < 3) {
      std::printf("--self-check 需要 GAM 样本路径\n");
      return 2;
    }
    return self_check_source_protection(argv[2]) ? 0 : 1;
  }
  if (argc < 3) {
    std::printf("缺少测试目录参数\n");
    return 2;
  }

  const std::string source = first;
  const std::wstring dir = poq::mem_detail::utf8_to_wide(argv[2]);
  ::CreateDirectoryW(dir.c_str(), nullptr);
  std::printf("source: %s\nwork dir: %s\n", source.c_str(), argv[2]);

  case_equal_length(source, dir);
  case_add_node(source, dir);
  case_remove_node(source, dir);
  case_clear_nodes(source, dir);
  case_add_item(source, dir);
  case_save_failure(source, dir);
  case_affix_layout_compatibility(source, dir);
  case_duplicate_selection_and_insertions(source, dir);
  case_nested_length_echoes(source, dir);
  case_trailerless_first_group(source, dir);

  std::printf("\n");
  if (g_failures > 0) {
    std::printf("FAIL: %d 项失败, %d 项跳过\n", g_failures, g_skipped);
    return 1;
  }
  if (g_skipped > 0) {
    std::printf("INCOMPLETE: 0 项失败, %d 项因条件不足未验证\n", g_skipped);
    return 2;
  }
  std::printf("PASS: 全部用例执行并断言通过\n");
  return 0;
}
