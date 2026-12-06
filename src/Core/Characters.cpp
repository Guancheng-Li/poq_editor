// 队伍角色属性结构体定义与读写(对应 Python poqeditor_py/characters.py)。
//
// 仅实现 UI 用到的固定偏移定位(locate_by_offsets)与字段读写,不包含全内存扫描
// (locate_members)与 CharCapture AOB hook--Python 的 main_window 也只用固定偏移定位。

#include "Core/Characters.h"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <set>
#include <stdexcept>
#include <utility>

namespace poq {

// ---------------------------------------------------------------------------
// Lossless conversion is required for editable game identity strings.
// ---------------------------------------------------------------------------
namespace {

std::optional<std::string> encode_character_string(const std::string& text) {
  if (text.find('\0') != std::string::npos || text.size() > 100) {
    return std::nullopt;
  }
  if (text.empty()) {
    return std::string();
  }
  const int wide_length = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                                static_cast<int>(text.size()), nullptr, 0);
  if (wide_length == 0) {
    return std::nullopt;
  }
  std::wstring wide_text(static_cast<size_t>(wide_length), L'\0');
  if (::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                            static_cast<int>(text.size()), wide_text.data(), wide_length) == 0) {
    return std::nullopt;
  }
  BOOL substituted = FALSE;
  char bytes[100]{};
  const int byte_length =
      ::WideCharToMultiByte(936, WC_NO_BEST_FIT_CHARS, wide_text.data(), wide_length, bytes,
                            sizeof(bytes), nullptr, &substituted);
  if (byte_length == 0 || substituted != FALSE) {
    return std::nullopt;
  }
  return std::string(bytes, static_cast<size_t>(byte_length));
}

}  // namespace

// ---------------------------------------------------------------------------
// 字段表
// ---------------------------------------------------------------------------
// 全部可选队友白名单(名字 -> 职业显示名,共 16 人)。
// 定位时槽内实际名字必须命中白名单才认(排除 NPC/杂物/脏数据);
// 下拉显示格式 = "职业-名字-别名"(如 刺客-荆无忌-jingwuji)。
const std::map<std::string, std::string>& known_members() {
  static const std::map<std::string, std::string> kMembers = {
      {"荆无忌", "刺客"}, {"田玥琳", "刺客"}, {"赵茜", "刺客"},   {"孔刚", "力士"},
      {"冒顿", "力士"},   {"黥布", "力士"},   {"方仲", "术士"},   {"昆蒲", "术士"},
      {"廖异", "术士"},   {"张良", "术士"},   {"淳于秋", "巫师"}, {"瑶彤", "巫师"},
      {"茵珠", "巫师"},   {"扶苏", "游侠"},   {"韩信", "游侠"},   {"李由", "游侠"},
  };
  return kMembers;
}

const std::vector<CharFieldCfg>& global_fields() {
  static const std::vector<CharFieldCfg> kFields = {
      CharFieldCfg{"金钱", 0x2C, 0, CharKind::Dword, {}, 0, 99999999, std::nullopt},
  };
  return kFields;
}

const std::vector<CharFieldCfg>& char_fields() {
  static const std::vector<CharFieldCfg> kFields = {
      CharFieldCfg{
          "姓名", 0x00, 0, CharKind::StringPtr, {}, std::nullopt, std::nullopt, std::nullopt},
      CharFieldCfg{
          "别名", 0x04, 0, CharKind::StringPtr, {}, std::nullopt, std::nullopt, std::nullopt},
      CharFieldCfg{"职业",
                   0x398,
                   0,
                   CharKind::Enum,
                   {{1, "游侠"}, {2, "力士"}, {3, "刺客"}, {4, "术士"}, {5, "巫师"}},
                   std::nullopt,
                   std::nullopt,
                   std::string("谨慎修改")},
      CharFieldCfg{"性别",
                   0x10,
                   0,
                   CharKind::Enum,
                   {{0, "男"}, {1, "女"}},
                   std::nullopt,
                   std::nullopt,
                   std::nullopt},
      CharFieldCfg{"等级", 0x0C, 0, CharKind::Dword, {}, 1, 99, std::nullopt},
      CharFieldCfg{"年龄", 0x14, 0, CharKind::Dword, {}, 1, 99, std::nullopt},
      // 经验/下一级 合成一对(UI 一个字段两个框, 中间斜杠; 与生命/精气同款)
      CharFieldCfg{"经验", 0x1C, 0x20, CharKind::Pair, {}, 0, std::nullopt, std::nullopt},
      CharFieldCfg{"声望", 0x28, 0, CharKind::Word, {}, 0, 65535, std::nullopt},
      CharFieldCfg{"生命", 0x30, 0x34, CharKind::Pair, {}, 0, 999999, std::nullopt},
      CharFieldCfg{"精气", 0x38, 0x3C, CharKind::Pair, {}, 0, 999999, std::nullopt},
      CharFieldCfg{"力量", 0x48, 0, CharKind::Dword, {}, 0, 9999, std::nullopt},
      CharFieldCfg{"体质", 0x4C, 0, CharKind::Dword, {}, 0, 9999, std::nullopt},
      CharFieldCfg{"敏捷", 0x50, 0, CharKind::Dword, {}, 0, 9999, std::nullopt},
      CharFieldCfg{"悟性", 0x58, 0, CharKind::Dword, {}, 0, 9999, std::nullopt},
      CharFieldCfg{"魅力", 0x5C, 0, CharKind::Dword, {}, 0, 9999, std::nullopt},
      CharFieldCfg{"智慧", 0x60, 0, CharKind::Dword, {}, 0, 9999, std::nullopt},
      CharFieldCfg{"普通攻击", 0x64, 0x68, CharKind::Pair, {}, 0, 9999, std::nullopt},
      CharFieldCfg{"金攻击", 0x6C, 0x70, CharKind::Pair, {}, 0, 9999, std::nullopt},
      CharFieldCfg{"木攻击", 0x74, 0x78, CharKind::Pair, {}, 0, 9999, std::nullopt},
      CharFieldCfg{"水攻击", 0x7C, 0x80, CharKind::Pair, {}, 0, 9999, std::nullopt},
      CharFieldCfg{"火攻击", 0x84, 0x88, CharKind::Pair, {}, 0, 9999, std::nullopt},
      CharFieldCfg{"土攻击", 0x8C, 0x90, CharKind::Pair, {}, 0, 9999, std::nullopt},
      CharFieldCfg{"普通防御", 0x94, 0, CharKind::Dword, {}, 0, 99999, std::nullopt},
      CharFieldCfg{"金防御", 0x98, 0, CharKind::Dword, {}, 0, 99999, std::nullopt},
      CharFieldCfg{"木防御", 0x9C, 0, CharKind::Dword, {}, 0, 99999, std::nullopt},
      CharFieldCfg{"水防御", 0xA0, 0, CharKind::Dword, {}, 0, 99999, std::nullopt},
      CharFieldCfg{"火防御", 0xA4, 0, CharKind::Dword, {}, 0, 99999, std::nullopt},
      CharFieldCfg{"土防御", 0xA8, 0, CharKind::Dword, {}, 0, 99999, std::nullopt},
      CharFieldCfg{"闪避率", 0xAC, 0, CharKind::Dword, {}, 0, 99999, std::nullopt},
      CharFieldCfg{"命中率", 0xB0, 0, CharKind::Dword, {}, 0, 99999, std::nullopt},
      // 视野: +0x198, 装"视野 +X"装备时该字段 +(X)(2026-09-24 差分实测: 175 -> 200)。
      // 2026-10-17 E1/E2/E3 实验结案: 直接写**任意值都安全**, 游戏只在换图/进图时
      // 读取派生迷雾(运行中不实时消费); 当初"写视野崩游戏"系当时保存路径其它字段
      // 的写入缺陷(已由 260929 加固修复), 本字段洗清嫌疑。
      CharFieldCfg{"视野（迷雾去除）", 0x198, 0, CharKind::Dword, {}, 0, 99999, std::nullopt},
      // 移动速度: +0x190, 穿/脱"移动速度 +X"装备时该字段 ±(X)(2026-10-17 差分实测:
      // 穿 100 词条布衣 0 -> 100, 脱下回落; 预测的 +0xBC 不对)。与视野同款行为:
      // 直接写安全, 换图/切场景时读取生效。**有效范围有限**: 100/300/500 实测变快,
      // 3000 实测反而变慢(移动计算对超大值溢出/饱和), 上限设 999。
      CharFieldCfg{"移动速度", 0x190, 0, CharKind::Dword, {}, 0, 999, std::nullopt},
      CharFieldCfg{"攻击速度", 0x194, 0, CharKind::Dword, {}, 0, 999, std::nullopt},
      CharFieldCfg{"剩余属性点", 0x274, 0, CharKind::Word, {}, 0, 65535, std::nullopt},
      CharFieldCfg{"剩余技能点", 0x278, 0, CharKind::Word, {}, 0, 65535, std::nullopt},
  };
  return kFields;
}

const std::map<std::string, std::map<std::string, uint32_t>>& member_offsets() {
  static const std::map<std::string, std::map<std::string, uint32_t>> kOffsets = {
      // Steam 版:EasyRPG.dll
      {"EasyRPG.dll",
       {
           {"扶苏", 0x4797FC},
           {"孔刚", 0x4799A4},
           {"田玥琳", 0x479AE8},
           {"张良", 0x479C14},
           {"瑶彤", 0x479D68},
       }},
      // v1.30 版:EasyRPG116.dll(CE 实测)
      {"EasyRPG116.dll",
       {
           {"扶苏", 0x37459C},
           {"孔刚", 0x374744},
           {"田玥琳", 0x374888},
           {"张良", 0x3749B4},
           {"瑶彤", 0x374B08},
       }},
  };
  return kOffsets;
}

// ---------------------------------------------------------------------------
// 固定偏移定位
// ---------------------------------------------------------------------------
namespace {
// 去掉首尾空白(名字字段常带尾部空格/制表填充)。
std::string trim_name(const std::string& s) {
  size_t a = s.find_first_not_of(" \t\r\n");
  if (a == std::string::npos) return "";
  size_t b = s.find_last_not_of(" \t\r\n");
  return s.substr(a, b - a + 1);
}
}  // namespace

std::vector<LocatedMember> locate_by_offsets(ProcessMemory& mem, unsigned int pid,
                                             const std::string& module, bool strict_filter,
                                             const std::vector<CharacterTarget>& retained_targets) {
  std::vector<LocatedMember> result;
  auto base_opt = ProcessMemory::find_module_base(pid, module);
  if (!base_opt) return result;
  uintptr_t base = *base_opt;
  auto it = member_offsets().find(module);
  if (it == member_offsets().end()) return result;

  // 固定偏移只作"窗口范围"用;实际槽位通过窗口内扫描识别(更稳)。
  // 已知偏移之间的地址可能指向非成员(如技能表),不逐档写死。
  std::vector<uint32_t> offsets;
  for (const auto& kv : it->second) offsets.push_back(kv.second);
  std::sort(offsets.begin(), offsets.end());
  const uint32_t kScanMargin = 0x500;  // 首尾各留余量,保证覆盖真实槽位
  uint32_t scan_lo = offsets.front();
  uint32_t scan_hi = offsets.back() + kScanMargin;

  std::map<uintptr_t, uintptr_t> verified_slots;
  std::set<uintptr_t> verified_addresses;
  for (const auto& target : retained_targets) {
    try {
      require_character_target(mem, target, target.session);
      verified_slots.emplace(target.slot_address, target.address);
      verified_addresses.insert(target.address);
    } catch (const std::exception&) {
      // A stale identity never grants an exception to the normal discovery filter.
    }
  }
  std::set<uintptr_t> seen_addresses;
  std::set<std::string> seen;  // 同名槽位合并(保留首次)
  for (uint32_t off = scan_lo; off <= scan_hi; off += 4) {
    try {
      unsigned int edi = mem.read_u_int32(base + off);
      if (!(edi > 0x10000 && edi < 0xFFFFFF00)) {
        continue;
      }
      uintptr_t struct_base = edi + 0x28;  // 结构体 = EDI + 0x28
      const auto verified_slot = verified_slots.find(base + off);
      const bool retained =
          verified_slot != verified_slots.end() && verified_slot->second == struct_base;
      if (!retained && verified_addresses.count(struct_base) != 0u) {
        continue;
      }
      if (seen_addresses.count(struct_base) != 0u) {
        continue;
      }
      unsigned int np = mem.read_u_int32(struct_base);  // 姓名指针 @ +0x00
      if (!(np > 0x10000 && np < 0xFFFFFF00)) {
        continue;
      }
      auto s_opt = mem.read_string_gbk(np, 40, 936);
      if (!s_opt) {
        continue;
      }
      std::string name = trim_name(*s_opt);  // 名字字段常带尾部空格,先 trim
      if (name.empty()) {
        continue;
      }
      // 别名与姓名相邻(+0x04 字符串指针)。扶苏为 player, 其余队友为拼音;
      // 读取失败时留空, 由 UI 用占位符显示, 不影响成员定位。
      std::string alias;
      unsigned int ap = mem.read_u_int32(struct_base + 0x04);  // 别名指针 @ +0x04
      if (ap > 0x10000 && ap < 0xFFFFFF00) {
        auto a_opt = mem.read_string_gbk(ap, 40, 936);
        if (a_opt) {
          alias = trim_name(*a_opt);
        }
      }
      // 白名单过滤(开关控制):名字必须是 16 个可选队友之一
      // (排除 NPC/杂物/脏数据;游戏槽位会随存档换人,不能按偏移写死身份)。
      // 关闭时不过滤(可能识别出其他角色,UI 上有开关+警告)。
      if (strict_filter && !retained && known_members().count(name) == 0u) {
        continue;
      }
      // 有效角色校验:等级 1-99(排除空槽残留)。
      // 生命/精气不校验:阵亡(hp=0)或被修改器改大(>99999)都是正常状态,
      // 之前的上下限过滤会把这类成员从列表里挤掉(如只剩 3 人)。
      if (strict_filter) {
        unsigned int lvl = mem.read_u_int32(struct_base + 0x0C);
        if (!(lvl >= 1 && lvl <= 99)) {
          continue;
        }
      }
      // 同名槽位合并(保留首次)
      if (!retained && seen.count(name) != 0u) {
        continue;
      }
      // Remembered edited names must not hide a newly discovered member of that name.
      if (!retained) {
        seen.insert(name);
      }
      seen_addresses.insert(struct_base);
      result.push_back(LocatedMember{name, alias, struct_base, base + off});
    } catch (...) {
      continue;
    }
  }
  return result;
}

// ---------------------------------------------------------------------------
// 调试辅助:不过滤地按槽位顺序读名字 + 校验详情
// ---------------------------------------------------------------------------
std::vector<std::string> probe_slot_names(ProcessMemory& mem, unsigned int pid,
                                          const std::string& module) {
  std::vector<std::string> out;
  auto base_opt = ProcessMemory::find_module_base(pid, module);
  if (!base_opt) return out;
  uintptr_t base = *base_opt;
  auto it = member_offsets().find(module);
  if (it == member_offsets().end()) return out;

  std::vector<uint32_t> offsets;
  for (const auto& kv : it->second) offsets.push_back(kv.second);
  std::sort(offsets.begin(), offsets.end());

  // 与定位一致:扫描整个窗口(而非逐档),显示每个槽位读到的内容。
  const uint32_t kScanMargin = 0x500;
  const uint32_t scan_lo = offsets.front();
  const uint32_t scan_hi = offsets.back() + kScanMargin;

  for (uint32_t off = scan_lo; off <= scan_hi; off += 4) {
    try {
      unsigned int edi = mem.read_u_int32(base + off);
      if (!(edi > 0x10000 && edi < 0xFFFFFF00)) {
        out.emplace_back("槽无效");
        continue;
      }
      uintptr_t struct_base = edi + 0x28;
      unsigned int np = mem.read_u_int32(struct_base);
      if (!(np > 0x10000 && np < 0xFFFFFF00)) {
        out.emplace_back("名字指针无效");
        continue;
      }
      auto s_opt = mem.read_string_gbk(np, 40, 936);
      if (!s_opt) {
        out.emplace_back("名字读失败");
        continue;
      }
      std::string name = trim_name(*s_opt);
      unsigned int lvl = 0;
      try {
        lvl = mem.read_u_int32(struct_base + 0x0C);
      } catch (...) {
      }
      std::string line;
      if (name.empty()) {
        line = "(空名字)";
      } else {
        line = "\"" + name + "\" 等级=" + std::to_string(lvl);
        bool in_wl = known_members().count(name) != 0;
        bool lvl_ok = lvl >= 1 && lvl <= 99;
        line += std::string("\n  白名单:") + (in_wl ? "过" : "×不认") +
                " 等级:" + (lvl_ok ? "过" : "×") + (in_wl && lvl_ok ? " → 可收" : " → 被过滤");
      }
      out.push_back(line);
    } catch (...) {
      out.emplace_back("读取异常");
    }
  }
  return out;
}

// ---------------------------------------------------------------------------
// 字段读写
// ---------------------------------------------------------------------------
CharacterTarget capture_character_target(ProcessMemory& memory, uintptr_t slot_address,
                                         uintptr_t address, uint64_t session) {
  if (!memory.is_open() || !memory.is_process_alive()) {
    throw std::runtime_error("游戏进程已退出，请重新初始化");
  }
  if (slot_address < 0x10000 || address < 0x10028 || address > 0xffffffffULL - 0x400 ||
      memory.read_u_int32(slot_address) != address - 0x28) {
    throw std::runtime_error("队伍槽位已变化，请重新读取人物属性");
  }
  CharacterTarget target;
  target.process_id = memory.target_pid();
  target.process_creation = memory.process_creation_time();
  target.session = session;
  target.address = address;
  target.slot_address = slot_address;
  target.name_pointer = memory.read_u_int32(address);
  target.alias_pointer = memory.read_u_int32(address + 4);
  const auto name = memory.read_string_gbk(target.name_pointer, 40, 936);
  if (!name || trim_name(*name).empty()) {
    throw std::runtime_error("人物身份不可读，请重新读取人物属性");
  }
  target.name = trim_name(*name);
  if (target.alias_pointer != 0 && target.alias_pointer != 0xffffffffu) {
    unsigned char first_byte = 0;
    if (!memory.read_buf(target.alias_pointer, &first_byte, 1)) {
      throw std::runtime_error("人物别名不可读，请重新读取人物属性");
    }
    const auto alias = memory.read_string_gbk(target.alias_pointer, 40, 936);
    if (first_byte != 0 && !alias) {
      throw std::runtime_error("人物别名不可读，请重新读取人物属性");
    }
    target.alias = alias ? trim_name(*alias) : "";
  }
  if (memory.read_u_int32(slot_address) != address - 0x28 ||
      memory.read_u_int32(address) != target.name_pointer ||
      memory.read_u_int32(address + 4) != target.alias_pointer) {
    throw std::runtime_error("读取期间人物已变化，请重新读取人物属性");
  }
  return target;
}

void require_character_target(ProcessMemory& memory, const CharacterTarget& target,
                              uint64_t session) {
  if (session != target.session || memory.target_pid() != target.process_id ||
      memory.process_creation_time() != target.process_creation) {
    throw std::runtime_error("人物属于上次连接，请重新读取人物属性");
  }
  const auto current =
      capture_character_target(memory, target.slot_address, target.address, session);
  if (current.name_pointer != target.name_pointer ||
      current.alias_pointer != target.alias_pointer || current.name != target.name ||
      current.alias != target.alias) {
    throw std::runtime_error("人物身份已变化，请重新读取人物属性");
  }
}

void restore_character_numeric_fields(ProcessMemory& memory, const CharacterTarget& target,
                                      uint64_t session,
                                      std::map<std::string, CharValue>& originals) {
  require_character_target(memory, target, session);
  std::string failures;
  for (auto entry = originals.begin(); entry != originals.end();) {
    const auto field = std::find_if(char_fields().begin(), char_fields().end(),
                                    [&](const auto& value) { return value.label == entry->first; });
    try {
      if (field == char_fields().end() || field->kind == CharKind::StringPtr || !field->writable) {
        throw std::runtime_error("Invalid numeric restoration field");
      }
      const auto& value = entry->second;
      if (field->kind == CharKind::Word) {
        memory.write_word(target.address + field->offset_lo, static_cast<uint16_t>(value.lo));
      } else {
        memory.write_u_int32(target.address + field->offset_lo, static_cast<uint32_t>(value.lo));
        if (field->kind == CharKind::Pair) {
          memory.write_u_int32(target.address + field->offset_hi, static_cast<uint32_t>(value.hi));
        }
      }
      const auto restored = read_char_field(memory, target.address, *field);
      if (!restored || restored->lo != value.lo ||
          (field->kind == CharKind::Pair && restored->hi != value.hi)) {
        throw std::runtime_error("Character snapshot restoration verification failed");
      }
      entry = originals.erase(entry);
    } catch (const std::exception&) {
      failures += entry->first + " ";
      ++entry;
    }
  }
  if (!failures.empty()) {
    throw std::runtime_error("人物原值恢复失败，已保留备份供重试：" + failures);
  }
}

std::optional<CharValue> read_char_field(ProcessMemory& mem, uintptr_t base,
                                         const CharFieldCfg& f) {
  try {
    CharValue v;
    if (f.kind == CharKind::Pair) {
      v.is_pair = true;
      v.lo = static_cast<int>(mem.read_u_int32(base + f.offset_lo));
      v.hi = static_cast<int>(mem.read_u_int32(base + f.offset_hi));
      return v;
    }
    if (f.kind == CharKind::StringPtr) {
      uintptr_t ptr = mem.read_u_int32(base + f.offset_lo);
      if (ptr < 0x10000 || ptr > 0xfffffffeu - 100) {
        return std::nullopt;
      }
      unsigned char first_byte = 0;
      if (!mem.read_buf(ptr, &first_byte, 1)) {
        return std::nullopt;
      }
      if (first_byte == 0) {
        return v;
      }
      auto s = mem.read_string_gbk(ptr, 100, 936);
      if (!s) {
        return std::nullopt;
      }
      v.str = *s;
      return v;
    }
    if (f.kind == CharKind::Word) {
      v.lo = static_cast<int>(mem.read_word(base + f.offset_lo));
      return v;
    }
    // dword / enum
    v.lo = static_cast<int>(mem.read_u_int32(base + f.offset_lo));
    return v;
  } catch (...) {
    return std::nullopt;
  }
}

bool write_char_field(ProcessMemory& mem, uintptr_t base, const CharFieldCfg& f,
                      const CharValue& v) {
  try {
    if (!f.writable || validate_value(f, v)) {
      return false;
    }
    if (f.kind == CharKind::Pair) {
      mem.write_u_int32(base + f.offset_lo, static_cast<unsigned int>(v.lo));
      mem.write_u_int32(base + f.offset_hi, static_cast<unsigned int>(v.hi));
      return true;
    }
    if (f.kind == CharKind::StringPtr) {
      uintptr_t ptr = mem.read_u_int32(base + f.offset_lo);
      if (ptr < 0x10000 || ptr > 0xfffffffeu - 100) {
        return false;
      }
      // Capacity is the remote GBK byte length, never the decoded UTF-8 length.
      constexpr size_t maximum_string_bytes = 100;
      size_t capacity = 0;
      for (; capacity <= maximum_string_bytes; ++capacity) {
        unsigned char byte = 0;
        if (!mem.read_buf(ptr + capacity, &byte, 1)) {
          return false;
        }
        if (byte == 0) {
          break;
        }
      }
      if (capacity > maximum_string_bytes) {
        return false;
      }
      auto encoded = encode_character_string(v.str);
      if (!encoded || encoded->size() > capacity) {
        return false;
      }
      std::string data = std::move(*encoded);
      data.push_back('\0');
      mem.write(ptr, std::vector<unsigned char>(data.begin(), data.end()));
      return true;
    }
    if (f.kind == CharKind::Word) {
      mem.write_word(base + f.offset_lo, static_cast<uint16_t>(v.lo));
      return true;
    }
    // dword / enum
    mem.write_u_int32(base + f.offset_lo, static_cast<unsigned int>(v.lo));
    return true;
  } catch (...) {
    return false;
  }
}

std::optional<std::string> validate_value(const CharFieldCfg& f, const CharValue& v) {
  if (f.kind == CharKind::StringPtr) {
    if (f.label == "姓名" && v.str.find_first_not_of(" \t\r\n") == std::string::npos) {
      return f.label + ":姓名不能为空";
    }
    if (f.label == "别名" && !v.str.empty() &&
        v.str.find_first_not_of(" \t\r\n") == std::string::npos) {
      return f.label + ":别名不能仅包含空白字符";
    }
    if (v.str.size() > 50) {
      return f.label + ":字符串长度不能超过 50";
    }
    if (!encode_character_string(v.str)) {
      return f.label + ":必须是游戏可以完整表示的 GBK 字符";
    }
    return std::nullopt;
  }
  if (f.kind == CharKind::Enum) {
    if (f.enum_map.count(v.lo) == 0) {
      return f.label + ":无效选项";
    }
    return std::nullopt;
  }
  if (f.kind == CharKind::Pair) {
    if (f.min && (v.lo < *f.min || v.hi < *f.min)) {
      return f.label + ":不能小于 " + std::to_string(*f.min);
    }
    if (f.max && (v.lo > *f.max || v.hi > *f.max)) {
      return f.label + ":不能大于 " + std::to_string(*f.max);
    }
    // 经验的 lo/hi 是"当前经验/下一级经验", 当前>下一级是合法改法(2026-10-17 用户
    // 要求去掉该校验); 其余成对字段(攻击/防御 min/max)保留此校验。
    if (v.lo > v.hi && f.label != "经验") {
      return f.label + ":下限不能大于上限";
    }
    return std::nullopt;
  }
  // dword / word
  if (f.min && v.lo < *f.min) {
    return f.label + ":不能小于 " + std::to_string(*f.min);
  }
  if (f.max && v.lo > *f.max) {
    return f.label + ":不能大于 " + std::to_string(*f.max);
  }
  return std::nullopt;
}

std::map<std::string, CharValue> read_all_char(ProcessMemory& mem, uintptr_t base) {
  std::map<std::string, CharValue> out;
  for (const auto& f : char_fields()) {
    auto v = read_char_field(mem, base, f);
    if (v) {
      out[f.label] = *v;
    }
  }
  return out;
}

std::map<std::string, CharValue> read_global_char(ProcessMemory& mem, uintptr_t base) {
  std::map<std::string, CharValue> out;
  for (const auto& f : global_fields()) {
    auto v = read_char_field(mem, base, f);
    if (v) {
      out[f.label] = *v;
    }
  }
  return out;
}

}  // namespace poq
