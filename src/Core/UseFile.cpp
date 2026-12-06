// `.use` 存档解析与定点改写实现。结构依据 docs/20261128_use_format_notes.md:
// 动态头部 -> 根对象树(类型 102/103 三组子对象, 其余一组) -> 尾部总长复读。
// 外层 DWORD/payload 均按 0x59+i 逐字节 XOR; payload 内 DWORD 再 ^0xAAABACAD。

#include "Core/UseFile.h"

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <utility>

#include "Core/Characters.h"
#include "Core/FileBackup.h"
#include "Core/TextCodec.h"
#include "Core/UseFileInternal.h"

namespace poq {

namespace {

constexpr uint32_t kInnerXor = 0xAAABACADu;
// 外层 DWORD 的 XOR 密钥按字节递增 0x59,0x5a,0x5b,0x5c; 作为小端整数读取时,
// 等价于与 0x5C5B5A59 异或(低字节 0x59 对应明文的第 0 个字节)。
constexpr uint32_t kOuterWordKey = 0x5C5B5A59u;
constexpr size_t kMaxDepth = 128;
constexpr size_t kMaxDword = 0xffffffffu;

constexpr uint32_t read_le32(const uint8_t* bytes) {
  return static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8) |
         (static_cast<uint32_t>(bytes[2]) << 16) | (static_cast<uint32_t>(bytes[3]) << 24);
}

struct Reader {
  const std::vector<uint8_t>& buf;
  size_t pos = 0;
  bool failed = false;

  explicit Reader(const std::vector<uint8_t>& b) : buf(b) {}

  uint32_t word() {
    if (failed || pos + 4 > buf.size()) {
      failed = pos + 4 > buf.size() || failed;
      return 0;
    }
    const uint8_t* b = buf.data() + pos;
    pos += 4;
    return read_le32(b) ^ kOuterWordKey;
  }
};

bool parse_header(const std::vector<uint8_t>& buf, size_t* root_start, std::string& err) {
  if (buf.size() < 0x10 || memcmp(buf.data(), "\x05\x00\x00\x00USER\x00", 9) != 0) {
    err = "不是有效的 .use 存档(缺少 USER 头)";
    return false;
  }
  Reader r(buf);
  r.pos = 0x0d;
  auto skip_blob = [&]() -> bool {
    const uint32_t len = r.word();
    if (r.failed || r.pos + len > buf.size()) {
      r.failed = true;
      return false;
    }
    r.pos += len;
    return true;
  };
  for (int i = 0; i < 3; ++i)
    if (!skip_blob()) break;
  r.word();
  if (!skip_blob()) {
    err = "头部场景路径越界";
    return false;
  }
  for (int i = 0; i < 4; ++i) r.word();
  if (!skip_blob() || !skip_blob()) {
    err = "头部字符串越界";
    return false;
  }
  if (r.failed) {
    err = "头部截断";
    return false;
  }
  *root_start = r.pos;
  return true;
}

uint32_t inner_word(const std::vector<uint8_t>& p, size_t off) {
  if (off + 4 > p.size()) return 0;
  return read_le32(p.data() + off) ^ kInnerXor;
}

bool inner_string(const std::vector<uint8_t>& p, size_t off, std::string* text, size_t* next) {
  const uint32_t len = inner_word(p, off);
  if (len < 1 || len > 4096 || off + 4 + len > p.size()) return false;
  std::string raw;
  raw.resize(len);
  for (size_t i = 0; i < len; ++i)
    raw[i] = static_cast<char>(p[off + 4 + i] ^ static_cast<uint8_t>(len + 0xa9 - i));
  if (raw.back() != '\0') return false;
  raw.pop_back();
  *text = gbk_to_utf8(raw);
  *next = off + 4 + len;
  return true;
}

uint32_t outer_word_at(const std::vector<uint8_t>& buf, size_t off) {
  return read_le32(buf.data() + off) ^ kOuterWordKey;
}

bool is_member_template(const UseNode& node) {
  std::string source;
  size_t next = 0;
  if (!inner_string(node.payload, 4, &source, &next)) {
    return false;
  }
  const size_t separator = source.find_last_of("/\\");
  if (separator == std::string::npos) {
    return false;
  }
  std::string template_name = source.substr(separator + 1);
  const std::string companion_prefix = "伙伴";
  if (template_name.compare(0, companion_prefix.size(), companion_prefix) == 0) {
    template_name.erase(0, companion_prefix.size());
  }
  // Source templates survive editing BOTH display strings. Profession alone is
  // insufficient: the non-companion Xu Wu also has profession 1 in the corpus.
  return known_members().find(template_name) != known_members().end();
}

// 把对象树节点解析到 out(含整棵子树)。返回消耗的字节数; 0 表示失败。
size_t read_node(const std::vector<uint8_t>& buf, size_t offset, size_t depth, UseNode* out,
                 size_t* payload_start, std::string& err) {
  if (depth > kMaxDepth) {
    err = "对象树过深";
    return 0;
  }
  if (offset + 4 > buf.size()) {
    err = "对象越界";
    return 0;
  }
  const size_t start = offset;
  const uint32_t len = outer_word_at(buf, offset);
  if (len > 0x20000 || offset + 4 + len + 12 > buf.size()) {
    err = "对象 payload 长度异常";
    return 0;
  }
  const size_t payload_pos = offset + 4;
  if (out) {
    out->payload.resize(len);
  }
  std::vector<uint8_t> local_payload;
  std::vector<uint8_t>& payload = out ? out->payload : local_payload;
  if (!out) payload.resize(len);
  for (size_t i = 0; i < len; ++i)
    payload[i] = buf[payload_pos + i] ^ static_cast<uint8_t>(0x59 + i);

  std::string source;
  size_t pos = 4;
  if (!inner_string(payload, pos, &source, &pos)) {
    err = "来源路径解析失败";
    return 0;
  }
  if (pos + 4 > payload.size()) {
    err = "类型字段越界";
    return 0;
  }
  const int kind = static_cast<int>(inner_word(payload, pos));
  pos += 4;
  const size_t name_off = pos;
  std::string name, alias;
  if (!inner_string(payload, pos, &name, &pos)) {
    err = "姓名解析失败";
    return 0;
  }
  const size_t alias_off = pos;
  if (!inner_string(payload, pos, &alias, &pos)) {
    err = "别名解析失败";
    return 0;
  }
  if (out) {
    out->kind = kind;
    out->name = name;
    out->alias = alias;
    out->name_off = name_off;
    out->alias_off = alias_off;
    out->a = pos;
    out->group_counts.clear();
    out->children.clear();
  }
  if (payload_start) *payload_start = payload_pos;

  const int groups = (kind == 102 || kind == 103) ? 3 : 1;
  size_t cursor = payload_pos + len;
  for (int g = 0; g < groups; ++g) {
    if (cursor + 4 > buf.size()) {
      err = "子对象计数越界";
      return 0;
    }
    const uint32_t count = outer_word_at(buf, cursor);
    cursor += 4;
    if (count > (buf.size() - cursor) / 12) {
      err = "子对象数不可能";
      return 0;
    }
    if (out) out->group_counts.push_back(count);
    for (uint32_t i = 0; i < count; ++i) {
      UseNode child;
      UseNode* child_out = out ? &child : nullptr;
      const size_t used = read_node(buf, cursor, depth + 1, child_out, nullptr, err);
      if (used == 0) return 0;
      cursor += used;
      if (out) out->children.push_back(std::move(child));
    }
  }
  if (cursor + 4 > buf.size()) {
    err = "节点总长越界";
    return 0;
  }
  const uint32_t total = outer_word_at(buf, cursor);
  cursor += 4;
  if (total != cursor - start) {
    err = "节点总长校验不符";
    return 0;
  }
  return cursor - start;
}

}  // namespace

const std::vector<UseFieldDef>& UseFile::field_defs() {
  static const std::vector<UseFieldDef> defs = {
      {"exp", "累积经验", 0, 717021057, {{0x1c, UseFieldKind::Dword}}},
      {"exp_next", "下一级经验", 1, 65183732, {{0x20, UseFieldKind::Dword}}},
      {"level", "等级", 1, 99, {{0x0c, UseFieldKind::Dword}}},
      {"reputation", "声望", 0, 32767, {{0x28, UseFieldKind::Word}}},
      {"hp_max",
       "最大生命",
       100,
       32767,
       {{0x34, UseFieldKind::Dword}, {0x298, UseFieldKind::Dword}}},
      {"sp_max",
       "最大精气",
       100,
       32767,
       {{0x3c, UseFieldKind::Dword}, {0x29c, UseFieldKind::Dword}}},
      {"str", "力量", 0, 32767, {{0x48, UseFieldKind::Dword}, {0x2a4, UseFieldKind::Dword}}},
      {"con", "体质", 0, 32767, {{0x4c, UseFieldKind::Dword}, {0x2a8, UseFieldKind::Dword}}},
      {"agi", "敏捷", 0, 32767, {{0x50, UseFieldKind::Dword}, {0x2ac, UseFieldKind::Dword}}},
      {"per", "悟性", 0, 32767, {{0x58, UseFieldKind::Dword}, {0x2b0, UseFieldKind::Dword}}},
      {"cha", "魅力", 0, 32767, {{0x5c, UseFieldKind::Dword}, {0x2b4, UseFieldKind::Dword}}},
      {"int", "智慧", 0, 32767, {{0x60, UseFieldKind::Dword}, {0x2b8, UseFieldKind::Dword}}},
      {"hit", "命中率*", 0, 32767, {{0xb0, UseFieldKind::Dword}}},
      {"dodge", "闪避率*", 0, 32767, {{0xac, UseFieldKind::Dword}}},
      {"attr_points", "剩余属性点", -1, 32767, {{0x274, UseFieldKind::Word}}},
      // 计划书原写 -1..256, 但样本里该字段实际为 901/907, 上限 256 会把合法值
      // 夹断, 这里按同组其他 Word 字段放宽到 32767。
      {"skill_points", "剩余技能点", -1, 32767, {{0x278, UseFieldKind::Word}}},
      // 以下字段直接改"实际值"不等于改到显示值, 还可能被游戏重算; 标签带 * 提示
      // 优先改装备词条(说明见 TabSave 底部)。
      {"move_speed", "移动速度加成*", 0, 1024, {{0x190, UseFieldKind::Dword}}},
      {"atk_speed", "攻击速度加成*", 0, 1024, {{0x194, UseFieldKind::Dword}}},
      {"sight", "视野*", 0, 1024, {{0x198, UseFieldKind::Dword}}},
      {"max_burden", "最大负重", 100, 32767, {{0x44, UseFieldKind::Dword}}},
      // 22 readonly USE saves from both installations: the five party classes
      // match 1..5 here; dynamic "Prof" instead reads 1 for all five classes.
      {"profession", "职业", 1, 5, {{0x398, UseFieldKind::Dword}}},
      {"gender", "性别", 0, 1, {{0x10, UseFieldKind::Dword}}},
      // Keep existing indices stable. Combat fields update both the saved
      // result and base value, as verified in the dual-field regression notes.
      {"attack_min",
       "普通攻击下限",
       0,
       9999,
       {{0x64, UseFieldKind::Dword}, {0x2bc, UseFieldKind::Dword}}},
      {"attack_max",
       "普通攻击上限",
       0,
       9999,
       {{0x68, UseFieldKind::Dword}, {0x2c0, UseFieldKind::Dword}}},
      {"metal_attack_min",
       "金攻击下限",
       0,
       9999,
       {{0x6c, UseFieldKind::Dword}, {0x2c4, UseFieldKind::Dword}}},
      {"metal_attack_max",
       "金攻击上限",
       0,
       9999,
       {{0x70, UseFieldKind::Dword}, {0x2c8, UseFieldKind::Dword}}},
      {"wood_attack_min",
       "木攻击下限",
       0,
       9999,
       {{0x74, UseFieldKind::Dword}, {0x2cc, UseFieldKind::Dword}}},
      {"wood_attack_max",
       "木攻击上限",
       0,
       9999,
       {{0x78, UseFieldKind::Dword}, {0x2d0, UseFieldKind::Dword}}},
      {"water_attack_min",
       "水攻击下限",
       0,
       9999,
       {{0x7c, UseFieldKind::Dword}, {0x2d4, UseFieldKind::Dword}}},
      {"water_attack_max",
       "水攻击上限",
       0,
       9999,
       {{0x80, UseFieldKind::Dword}, {0x2d8, UseFieldKind::Dword}}},
      {"fire_attack_min",
       "火攻击下限",
       0,
       9999,
       {{0x84, UseFieldKind::Dword}, {0x2dc, UseFieldKind::Dword}}},
      {"fire_attack_max",
       "火攻击上限",
       0,
       9999,
       {{0x88, UseFieldKind::Dword}, {0x2e0, UseFieldKind::Dword}}},
      {"earth_attack_min",
       "土攻击下限",
       0,
       9999,
       {{0x8c, UseFieldKind::Dword}, {0x2e4, UseFieldKind::Dword}}},
      {"earth_attack_max",
       "土攻击上限",
       0,
       9999,
       {{0x90, UseFieldKind::Dword}, {0x2e8, UseFieldKind::Dword}}},
      {"defense",
       "普通防御",
       0,
       99999,
       {{0x94, UseFieldKind::Dword}, {0x2ec, UseFieldKind::Dword}}},
      {"metal_defense",
       "金防御",
       0,
       99999,
       {{0x98, UseFieldKind::Dword}, {0x2f0, UseFieldKind::Dword}}},
      {"wood_defense",
       "木防御",
       0,
       99999,
       {{0x9c, UseFieldKind::Dword}, {0x2f4, UseFieldKind::Dword}}},
      {"water_defense",
       "水防御",
       0,
       99999,
       {{0xa0, UseFieldKind::Dword}, {0x2f8, UseFieldKind::Dword}}},
      {"fire_defense",
       "火防御",
       0,
       99999,
       {{0xa4, UseFieldKind::Dword}, {0x2fc, UseFieldKind::Dword}}},
      {"earth_defense",
       "土防御",
       0,
       99999,
       {{0xa8, UseFieldKind::Dword}, {0x300, UseFieldKind::Dword}}},
  };
  return defs;
}

bool UseFile::load(const std::string& path, UseScene& out, std::string& err) {
  err.clear();
  FILE* fp = nullptr;
  if (fopen_s(&fp, path.c_str(), "rb") != 0 || !fp) {
    err = "无法打开文件";
    return false;
  }
  fseek(fp, 0, SEEK_END);
  const long sz = ftell(fp);
  fseek(fp, 0, SEEK_SET);
  if (sz < 0x100 || sz > 0x8000000L) {
    fclose(fp);
    err = "文件尺寸异常";
    return false;
  }
  std::vector<uint8_t> buf(static_cast<size_t>(sz));
  const bool read_ok = fread(buf.data(), 1, buf.size(), fp) == buf.size();
  fclose(fp);
  if (!read_ok) {
    err = "文件读取失败";
    return false;
  }
  return load_from_buf(buf, out, err);
}

bool UseFile::load_from_buf(const std::vector<uint8_t>& buf, UseScene& out, std::string& err) {
  err.clear();
  out = UseScene();
  out.buf = buf;
  size_t root_start = 0;
  if (!parse_header(buf, &root_start, err)) return false;
  size_t root_payload_start = 0;
  const size_t used = read_node(buf, root_start, 0, &out.root, &root_payload_start, err);
  if (used == 0) return false;
  out.root_start = root_start;
  out.root_len = used;

  UseMember leader;
  leader.name = out.root.name;
  leader.alias = out.root.alias;
  leader.kind = out.root.kind;
  leader.payload_start = root_payload_start;
  leader.payload_len = out.root.payload_size();
  leader.a = out.root.a;
  out.members.push_back(leader);

  // 根对象第二组是人物记录: 下标从第一组子对象数开始。
  if (out.root.group_counts.size() < 2) {
    err = "根分组数异常";
    return false;
  }
  const size_t group2_begin = out.root.group_counts[0];
  const size_t group2_end = group2_begin + out.root.group_counts[1];
  for (size_t i = group2_begin; i < group2_end && i < out.root.children.size(); ++i) {
    const UseNode& child = out.root.children[i];
    if (child.kind != 102 && child.kind != 103) continue;
    if (!is_member_template(child)) {
      continue;
    }
    UseMember member;
    member.name = child.name;
    member.alias = child.alias;
    member.kind = child.kind;
    member.path.push_back(static_cast<int>(i));
    member.a = child.a;
    member.payload_len = child.payload_size();
    out.members.push_back(member);
  }
  // 诊断用的文件偏移: 按树重新走一遍太啰嗦, 这里只保留队长; 其余成员由 UI 按 path 取。
  const size_t end = root_start + used;
  if (end + 4 > buf.size()) {
    err = "尾部缺失";
    return false;
  }
  if (outer_word_at(buf, end) != used) {
    err = "尾部总长不符";
    return false;
  }
  return true;
}

namespace {

// 把 payload 内偏移 off 的 dword 解码 / 编码(内层 ^0xAAABACAD)。
bool decode_at(const std::vector<uint8_t>& payload, size_t off, uint32_t* value) {
  if (off + 4 > payload.size()) return false;
  *value = read_le32(payload.data() + off) ^ kInnerXor;
  return true;
}

void encode_at(std::vector<uint8_t>& payload, size_t off, uint32_t value) {
  const uint32_t encoded = value ^ kInnerXor;
  payload[off] = static_cast<uint8_t>(encoded & 0xff);
  payload[off + 1] = static_cast<uint8_t>((encoded >> 8) & 0xff);
  payload[off + 2] = static_cast<uint8_t>((encoded >> 16) & 0xff);
  payload[off + 3] = static_cast<uint8_t>((encoded >> 24) & 0xff);
}

void append_outer_word(std::vector<uint8_t>& out, uint32_t value) {
  const uint32_t encoded = value ^ kOuterWordKey;
  out.push_back(static_cast<uint8_t>(encoded & 0xff));
  out.push_back(static_cast<uint8_t>((encoded >> 8) & 0xff));
  out.push_back(static_cast<uint8_t>((encoded >> 16) & 0xff));
  out.push_back(static_cast<uint8_t>((encoded >> 24) & 0xff));
}

// 按对象树重编码一个节点: [payload 长度][payload(0x59+i)][各组计数+子节点][节点总长]。
bool append_node(const UseNode& node, std::vector<uint8_t>& out, size_t depth, std::string& err) {
  if (depth > kMaxDepth || node.payload.size() > 0x20000u) {
    err = "对象树深度或 payload 长度异常";
    return false;
  }
  const size_t expected_groups = (node.kind == 102 || node.kind == 103) ? 3u : 1u;
  if (node.group_counts.size() != expected_groups) {
    err = "对象子组数量不符";
    return false;
  }
  size_t child_count = 0;
  for (uint32_t count : node.group_counts) {
    if (count > node.children.size() - child_count) {
      err = "子对象数量与分组计数不符";
      return false;
    }
    child_count += count;
  }
  if (child_count != node.children.size()) {
    err = "子对象数量与分组计数不符";
    return false;
  }
  const size_t start = out.size();
  append_outer_word(out, node.payload_size());
  for (size_t i = 0; i < node.payload.size(); ++i) {
    out.push_back(node.payload[i] ^ static_cast<uint8_t>(0x59 + i));
  }
  size_t child = 0;
  for (uint32_t count : node.group_counts) {
    append_outer_word(out, count);
    for (uint32_t index = 0; index < count; ++index) {
      if (!append_node(node.children[child++], out, depth + 1, err)) {
        return false;
      }
    }
  }
  const size_t total = out.size() + 4 - start;
  if (total > kMaxDword) {
    err = "对象总长度超出 DWORD 范围";
    return false;
  }
  append_outer_word(out, static_cast<uint32_t>(total));
  return true;
}

// 把 UTF-8 文本按 .use 字符串编码追加到 out(长度含结尾 NUL, GBK 字节再 ^ 密钥)。
bool append_inner_string(const std::string& utf8_text, bool gbk, std::vector<uint8_t>* out) {
  if (utf8_text.find('\0') != std::string::npos || utf8_text.size() > 4095u * 3u) {
    return false;
  }
  const std::string bytes = gbk ? utf8_to_gbk(utf8_text) : utf8_text;
  // Round-trip equality rejects invalid UTF-8, default-character substitution
  // and Windows best-fit mappings without duplicating TextCodec conversion.
  if (gbk && gbk_to_utf8(bytes) != utf8_text) {
    return false;
  }
  if (bytes.size() > 4095u) {
    return false;
  }
  const uint32_t len = static_cast<uint32_t>(bytes.size()) + 1;
  const uint32_t encoded_len = len ^ kInnerXor;
  out->push_back(static_cast<uint8_t>(encoded_len & 0xff));
  out->push_back(static_cast<uint8_t>((encoded_len >> 8) & 0xff));
  out->push_back(static_cast<uint8_t>((encoded_len >> 16) & 0xff));
  out->push_back(static_cast<uint8_t>((encoded_len >> 24) & 0xff));
  for (size_t i = 0; i < bytes.size(); ++i)
    out->push_back(static_cast<uint8_t>(bytes[i]) ^ static_cast<uint8_t>(len + 0xa9 - i));
  // 结尾 NUL: 0 ^ (len + 0xa9 - (len - 1)) = 0xaa
  out->push_back(static_cast<uint8_t>(0xaa));
  return true;
}

}  // namespace

const UseNode* UseFile::node_at(const UseScene& s, const std::vector<int>& path) {
  const UseNode* node = &s.root;
  for (int index : path) {
    if (index < 0 || static_cast<size_t>(index) >= node->children.size()) return nullptr;
    node = &node->children[static_cast<size_t>(index)];
  }
  return node;
}

UseNode* UseFile::node_at(UseScene& s, const std::vector<int>& path) {
  UseNode* node = &s.root;
  for (int index : path) {
    if (index < 0 || static_cast<size_t>(index) >= node->children.size()) return nullptr;
    node = &node->children[static_cast<size_t>(index)];
  }
  return node;
}

bool UseFile::write_member_identity(UseScene& scene, const UseMember& member,
                                    const std::string& name, const std::string& alias,
                                    std::string& err) {
  err.clear();
  UseNode* node = node_at(scene, member.path);
  UseMember* matching_member = nullptr;
  for (UseMember& candidate : scene.members) {
    if (candidate.path == member.path) {
      matching_member = &candidate;
      break;
    }
  }
  if (node == nullptr || matching_member == nullptr || (node->kind != 102 && node->kind != 103)) {
    err = "Invalid member path";
    return false;
  }
  // Character payloads contain two independently sized blocks. The first
  // contains identity and repeats its size at its end; the trailing property
  // block (including player quest variables) must retain its bytes and size.
  const uint32_t original_block_size = inner_word(node->payload, 0);
  if (original_block_size < node->a + 4 || original_block_size > node->payload.size() ||
      inner_word(node->payload, original_block_size - 4) != original_block_size) {
    err = "Invalid character identity block length";
    return false;
  }
  // Copy only payload/header metadata; child trees can be large and never change.
  UseNode edited;
  edited.kind = node->kind;
  edited.payload = node->payload;
  if (!refresh_header(edited) || !write_inner_string(edited, edited.name_off, name) ||
      !write_inner_string(edited, edited.alias_off, alias) || edited.payload.size() > 0x20000u) {
    err = "Identity must be lossless GBK, without NUL, and at most 4095 encoded bytes";
    return false;
  }
  const size_t edited_block_size = original_block_size - node->a + edited.a;
  encode_at(edited.payload, 0, static_cast<uint32_t>(edited_block_size));
  encode_at(edited.payload, edited_block_size - 4, static_cast<uint32_t>(edited_block_size));
  node->payload = std::move(edited.payload);
  node->name = std::move(edited.name);
  node->alias = std::move(edited.alias);
  node->name_off = edited.name_off;
  node->alias_off = edited.alias_off;
  node->a = edited.a;
  matching_member->name = node->name;
  matching_member->alias = node->alias;
  matching_member->a = node->a;
  matching_member->payload_len = node->payload_size();
  return true;
}

bool UseFile::read_inner_dword(const UseNode& node, size_t off, uint32_t* out) {
  if (!out) return false;
  return decode_at(node.payload, off, out);
}

bool UseFile::write_inner_dword(UseNode& node, size_t off, uint32_t value) {
  if (off + 4 > node.payload.size()) return false;
  encode_at(node.payload, off, value);
  return true;
}

bool UseFile::read_inner_string(const UseNode& node, size_t off, std::string* text, size_t* next) {
  if (!text || !next) return false;
  return inner_string(node.payload, off, text, next);
}

bool UseFile::write_inner_string(UseNode& node, size_t off, const std::string& text) {
  if (off + 4 > node.payload.size()) return false;
  const uint32_t old_len = inner_word(node.payload, off);
  if (old_len < 1 || off + 4 + old_len > node.payload.size()) return false;
  std::vector<uint8_t> encoded;
  if (!append_inner_string(text, true, &encoded)) return false;
  node.payload.erase(node.payload.begin() + static_cast<ptrdiff_t>(off),
                     node.payload.begin() + static_cast<ptrdiff_t>(off + 4 + old_len));
  node.payload.insert(node.payload.begin() + static_cast<ptrdiff_t>(off), encoded.begin(),
                      encoded.end());
  return refresh_header(node);
}

bool UseFile::refresh_header(UseNode& node) {
  std::string source;
  size_t pos = 4;
  if (!inner_string(node.payload, pos, &source, &pos)) return false;
  if (pos + 4 > node.payload.size()) return false;
  const size_t name_off = pos + 4;
  std::string name;
  if (!inner_string(node.payload, name_off, &name, &pos)) return false;
  const size_t alias_off = pos;
  std::string alias;
  if (!inner_string(node.payload, alias_off, &alias, &pos)) return false;
  node.name_off = name_off;
  node.alias_off = alias_off;
  node.a = pos;
  node.name = name;
  node.alias = alias;
  return true;
}

void UseFile::sync_item_lengths(UseNode& node) {
  if (node.kind != 101) return;
  if (node.payload.size() < 8) return;
  encode_at(node.payload, 0, node.payload_size());
  encode_at(node.payload, node.payload.size() - 4, node.payload_size());
}

bool UseFile::read_field(const UseScene& s, const UseMember& m, size_t def_index, int64_t* out) {
  const auto& defs = field_defs();
  if (def_index >= defs.size() || !out || defs[def_index].positions.empty()) return false;
  const UseNode* node = node_at(s, m.path);
  if (!node) return false;
  const UseFieldPos& p = defs[def_index].positions[0];
  uint32_t value = 0;
  if (!decode_at(node->payload, node->a + p.rel, &value)) return false;
  *out = (p.kind == UseFieldKind::Word) ? static_cast<int64_t>(static_cast<int16_t>(value))
                                        : static_cast<int64_t>(static_cast<int32_t>(value));
  return true;
}

bool UseFile::write_field(UseScene& s, const UseMember& m, size_t def_index, int64_t value) {
  const auto& defs = field_defs();
  if (def_index >= defs.size()) return false;
  const UseFieldDef& def = defs[def_index];
  if (value < def.min || value > def.max) return false;
  UseNode* node = node_at(s, m.path);
  if (!node) return false;
  for (const UseFieldPos& p : def.positions) {
    const size_t off = node->a + p.rel;
    uint32_t decoded = 0;
    if (p.kind == UseFieldKind::Word) {
      uint32_t current = 0;
      if (!decode_at(node->payload, off, &current)) return false;
      decoded = (current & 0xffff0000u) | (static_cast<uint32_t>(value) & 0xffffu);
    } else {
      decoded = static_cast<uint32_t>(value);
    }
    if (off + 4 > node->payload.size()) return false;
    encode_at(node->payload, off, decoded);
  }
  return true;
}

bool UseFile::read_money(const UseScene& s, int64_t* out) {
  if (!out) return false;
  uint32_t value = 0;
  if (!decode_at(s.root.payload, s.root.a + 0x2c, &value)) return false;
  *out = static_cast<int64_t>(static_cast<int32_t>(value));
  return true;
}

bool UseFile::write_money(UseScene& s, int64_t value) {
  if (value < 0 || value > 9999999) return false;
  const size_t off = s.root.a + 0x2c;
  if (off + 4 > s.root.payload.size()) return false;
  encode_at(s.root.payload, off, static_cast<uint32_t>(value));
  return true;
}

bool UseFile::backup_with_timestamp(const std::wstring& source_path, std::wstring* backup_path) {
  // 统一实现见 Core/FileBackup: <原文件名含后缀>.<YYYYMMDDHHMMSS>.bak。
  return FileBackup::create_backup(source_path, backup_path);
}

bool UseFile::serialize(const UseScene& s, std::vector<uint8_t>* out, std::string& err) {
  if (!out) {
    err = "输出缓冲为空";
    return false;
  }
  if (s.root_start > s.buf.size()) {
    err = "根对象起点越界";
    return false;
  }
  std::vector<uint8_t> root_bytes;
  if (!append_node(s.root, root_bytes, 0, err)) {
    return false;
  }
  out->assign(s.buf.begin(), s.buf.begin() + static_cast<ptrdiff_t>(s.root_start));
  out->insert(out->end(), root_bytes.begin(), root_bytes.end());
  append_outer_word(*out, static_cast<uint32_t>(root_bytes.size()));
  return true;
}

bool UseFile::save(const std::string& path, const UseScene& s, std::string& err,
                   std::vector<uint8_t>* written) {
  return usefile_detail::save_with_write_ops(path, s, err, written, SaveFileWriteOps{});
}

bool usefile_detail::save_with_write_ops(const std::string& path, const UseScene& s,
                                         std::string& err, std::vector<uint8_t>* written,
                                         const SaveFileWriteOps& ops) {
  err.clear();
  std::vector<uint8_t> bytes;
  if (!UseFile::serialize(s, &bytes, err)) {
    return false;
  }
  UseScene verify;
  if (!UseFile::load_from_buf(bytes, verify, err)) {
    err = "写回前结构复验失败: " + err;
    return false;
  }
  if (verify.members.size() != s.members.size()) {
    err = "复验队伍人数不一致";
    return false;
  }
  const std::string tmp = path + ".tmp";
  FILE* fp = nullptr;
  if (fopen_s(&fp, tmp.c_str(), "wb") != 0 || !fp) {
    err = "无法写临时文件";
    return false;
  }
  if (!write_save_bytes_and_close(fp, bytes, ops)) {
    err = "写入临时文件失败";
    DeleteFileA(tmp.c_str());
    return false;
  }
  if (!MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
    err = "替换源文件失败";
    DeleteFileA(tmp.c_str());
    return false;
  }
  // 成功后才交出实际写出的字节, 供调用方做下一次比较基准。
  if (written) *written = std::move(bytes);
  return true;
}

}  // namespace poq
