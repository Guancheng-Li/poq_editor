// GameModder —— 物品指针 / 基础属性读写。
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>

#include "Core/GameModder.h"
#include "Core/GameModderInternal.h"

namespace poq {

using modder_detail::addr_hex8;
using modder_detail::append_cmp_esi_imm;
using modder_detail::append_le32;
using modder_detail::gbk_encode_one;
using modder_detail::hex_bytes;
using modder_detail::utf8_to_codepoints;

namespace {

uintptr_t checked_field_address(uintptr_t base, uint32_t offset, size_t size) {
  constexpr uintptr_t maximum_address = 0xFFFFFFFEu;
  if (offset > 0x1000 || base < 0x10000 || base > maximum_address || size == 0 ||
      size - 1 > maximum_address - base || offset > maximum_address - base - (size - 1))
    throw std::runtime_error("Invalid item field address or offset.");
  return base + offset;
}

std::string probe_string_bytes(ProcessMemory& memory, uintptr_t address) {
  std::string bytes;
  for (uint32_t index = 0; index <= 100; ++index) {
    unsigned char byte = 0;
    if (!memory.read_buf(checked_field_address(address, index, 1), &byte, 1))
      throw std::runtime_error("Cannot probe item string capacity.");
    if (byte == 0) return bytes;
    bytes.push_back(static_cast<char>(byte));
  }
  throw std::runtime_error("Item string has no terminator within 100 bytes.");
}

std::string encode_field_string(const std::string& text, int configured_codepage) {
  if (text.find('\0') != std::string::npos || text.size() > 400)
    throw std::runtime_error("Invalid or overlong item string.");
  if (configured_codepage < 0) throw std::runtime_error("Invalid item string codepage.");
  if (text.empty()) return {};
  const int text_size = static_cast<int>(text.size());
  const int wide_size =
      MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), text_size, nullptr, 0);
  if (wide_size == 0) throw std::runtime_error("Invalid UTF-8 item string.");
  std::wstring wide_text(static_cast<size_t>(wide_size), L'\0');
  if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), text_size, wide_text.data(),
                          wide_size) != wide_size)
    throw std::runtime_error("Cannot decode item string.");
  const UINT codepage = configured_codepage == 0 ? 936u : static_cast<UINT>(configured_codepage);
  const bool utf8_codepage = codepage == CP_UTF8;
  const DWORD flags = utf8_codepage ? WC_ERR_INVALID_CHARS : WC_NO_BEST_FIT_CHARS;
  BOOL substituted = FALSE;
  const int encoded_size =
      WideCharToMultiByte(codepage, flags, wide_text.data(), wide_size, nullptr, 0, nullptr,
                          utf8_codepage ? nullptr : &substituted);
  if (encoded_size <= 0 || substituted)
    throw std::runtime_error("Item string cannot be represented in its codepage.");
  std::string encoded(static_cast<size_t>(encoded_size), '\0');
  if (WideCharToMultiByte(codepage, flags, wide_text.data(), wide_size, encoded.data(),
                          encoded_size, nullptr,
                          utf8_codepage ? nullptr : &substituted) != encoded_size ||
      substituted)
    throw std::runtime_error("Cannot encode item string.");
  return encoded;
}

struct StringWritePlan {
  uintptr_t address = 0;
  std::vector<unsigned char> bytes;
};

StringWritePlan prepare_string_write(ProcessMemory& memory, uintptr_t item_base,
                                     const BasicFieldCfg& field, const std::string& text) {
  const uintptr_t pointer = memory.read_u_int32(checked_field_address(item_base, field.offset, 4));
  const std::string original = probe_string_bytes(memory, pointer);
  const std::string replacement = encode_field_string(text, field.codepage);
  if (replacement == original) return {};
  if (replacement.size() > original.size())
    throw std::runtime_error("Replacement item string exceeds its original byte capacity.");
  StringWritePlan plan;
  plan.address = pointer;
  plan.bytes.assign(replacement.begin(), replacement.end());
  plan.bytes.push_back(0);
  return plan;
}

}  // namespace

uintptr_t GameModder::get_item_pointer() {
  return read_capture_record()[0];
}

uintptr_t GameModder::get_item_base() {
  uintptr_t p = get_item_pointer();
  if (!cur_item_addr_)
    throw std::runtime_error("尚未开始道具捕获:请先初始化, 再到道具页点击\"读取属性\"。");
  if (p == 0 || p == 0xFFFFFFFF)
    throw std::runtime_error("当前无手持物品:请在游戏中拾起物品并保持在光标上,再读取/保存。");
  return p + static_cast<uintptr_t>(static_cast<long long>(config_.current().item_base_adjust));
}

// ============================================================================
// 基础属性:读
// ============================================================================

BasicState GameModder::read_basic_fields(uintptr_t item_base) {
  BasicState result;
  const ModeCfg& mode = config_.current();
  // 读"类型"字段值,用于条件/强制判定
  const BasicFieldCfg* type_field = nullptr;
  for (const auto& f : mode.basic_fields)
    if (f.label == "类型") {
      type_field = &f;
      break;
    }
  std::optional<int> type_val;
  if (type_field) type_val = static_cast<int>(mem_.read_u_int32(item_base + type_field->offset));

  for (const auto& f : mode.basic_fields) {
    if (f.type == "string_ptr") {
      result.strs[f.label] = read_string_field(item_base, f);
    } else if (f.type == "word") {
      result.ints[f.label] = static_cast<int>(mem_.read_word(item_base + f.offset));
    } else {  // dword / enum
      result.ints[f.label] = static_cast<int>(mem_.read_u_int32(item_base + f.offset));
    }
  }
  // force_when:类型为箭/矢时,孔数/耐久度/耐久度上限强制为指定值
  for (const auto& f : mode.basic_fields) {
    if (f.force_when && f.is_forced(type_val)) result.ints[f.label] = f.force_when->value;
  }
  // 弓箭数量:非箭/矢显示 -1
  for (const auto& f : mode.basic_fields) {
    if (f.conditional && f.conditional->field == "类型") {
      bool in = type_val && std::find(f.conditional->values.begin(), f.conditional->values.end(),
                                      *type_val) != f.conditional->values.end();
      if (!in) result.ints[f.label] = -1;
    }
  }
  return result;
}

std::string GameModder::read_string_field(uintptr_t item_base, const BasicFieldCfg& f) {
  try {
    const uintptr_t pointer = mem_.read_u_int32(checked_field_address(item_base, f.offset, 4));
    const std::string bytes = probe_string_bytes(mem_, pointer);
    if (bytes.empty() || f.codepage < 0) return "未知物品";
    const UINT codepage = f.codepage == 0 ? 936u : static_cast<UINT>(f.codepage);
    const int byte_count = static_cast<int>(bytes.size());
    const int wide_size =
        MultiByteToWideChar(codepage, MB_ERR_INVALID_CHARS, bytes.data(), byte_count, nullptr, 0);
    if (wide_size <= 0) return "未知物品";
    std::wstring wide_text(static_cast<size_t>(wide_size), L'\0');
    if (MultiByteToWideChar(codepage, MB_ERR_INVALID_CHARS, bytes.data(), byte_count,
                            wide_text.data(), wide_size) != wide_size)
      return "未知物品";
    const int utf8_size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide_text.data(),
                                              wide_size, nullptr, 0, nullptr, nullptr);
    if (utf8_size <= 0) return "未知物品";
    std::string text(static_cast<size_t>(utf8_size), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide_text.data(), wide_size, text.data(),
                            utf8_size, nullptr, nullptr) != utf8_size)
      return "未知物品";
    return text;
  } catch (...) {
    return "未知物品";
  }
}

void GameModder::write_string_field(uintptr_t item_base, const BasicFieldCfg& f,
                                    const std::string& text) {
  const auto plan = prepare_string_write(mem_, item_base, f, text);
  if (!plan.bytes.empty()) mem_.write(plan.address, plan.bytes);
}

// ============================================================================
// 基础属性:写(含校验/clamp)
// ============================================================================

void GameModder::write_basic_fields(uintptr_t item_base, const BasicState& values) {
  const ModeCfg& mode = config_.current();
  std::map<std::string, StringWritePlan> string_plans;
  // Complete string probes and layout validation before writing any basic field.
  for (const auto& field : mode.basic_fields) {
    checked_field_address(item_base, field.offset, field.type == "word" ? 2 : 4);
    if (field.min && field.max && *field.min > *field.max)
      throw std::runtime_error("Invalid basic field range.");
    const auto replacement = values.strs.find(field.label);
    if (!field.readonly && field.type == "string_ptr" && replacement != values.strs.end())
      string_plans.emplace(field.label,
                           prepare_string_write(mem_, item_base, field, replacement->second));
  }
  // 类型值(force_when/conditional 都引用它):优先输入值,否则读内存
  const BasicFieldCfg* type_field = nullptr;
  for (const auto& f : mode.basic_fields)
    if (f.label == "类型") {
      type_field = &f;
      break;
    }
  std::optional<int> type_val;
  auto tv_it = values.ints.find("类型");
  if (tv_it != values.ints.end()) {
    type_val = tv_it->second;
  } else if (type_field) {
    try {
      type_val = static_cast<int>(mem_.read_u_int32(item_base + type_field->offset));
    } catch (...) {
      type_val = std::nullopt;
    }
  }

  // 耐久度上限写入值(强制或 clamp),供耐久度 max_ref 使用
  const BasicFieldCfg* cap_field = nullptr;
  for (const auto& f : mode.basic_fields)
    if (f.label == "耐久度上限") {
      cap_field = &f;
      break;
    }
  std::optional<int> cap_val;
  if (cap_field && values.ints.count(cap_field->label) && !cap_field->readonly) {
    if (cap_field->is_forced(type_val))
      cap_val = cap_field->force_when->value;
    else
      cap_val = cap_field->clamp(values.ints.at(cap_field->label));
  }

  // 快照当前耐久度/上限(补满判定用;强制时不需)
  const BasicFieldCfg* dur_field = nullptr;
  for (const auto& f : mode.basic_fields)
    if (f.max_ref) {
      dur_field = &f;
      break;
    }
  std::optional<int> mem_dur, mem_cap;
  if (dur_field && !dur_field->is_forced(type_val)) {
    try {
      mem_dur = static_cast<int>(mem_.read_u_int32(item_base + dur_field->offset));
    } catch (...) {
      mem_dur = std::nullopt;
    }
  }
  if (cap_field) {
    try {
      mem_cap = static_cast<int>(mem_.read_u_int32(item_base + cap_field->offset));
    } catch (...) {
      mem_cap = std::nullopt;
    }
  }

  // 第一遍:写无依赖、无强制的字段(含 类型、武器名字)
  for (const auto& f : mode.basic_fields) {
    bool has = values.ints.count(f.label) > 0 || values.strs.count(f.label) > 0;
    if (!has || f.readonly) continue;
    if (f.type == "string_ptr") {
      // 字符串字段(武器名字)直接写
      const auto plan = string_plans.find(f.label);
      if (plan != string_plans.end() && !plan->second.bytes.empty())
        mem_.write(plan->second.address, plan->second.bytes);
      continue;
    }
    auto it = values.ints.find(f.label);
    if (it == values.ints.end()) continue;
    if (f.max_ref || f.conditional || f.force_when) continue;
    write_field(item_base, f, f.clamp(it->second));
  }

  // 第二遍:写依赖/强制字段
  for (const auto& f : mode.basic_fields) {
    auto it = values.ints.find(f.label);
    if (it == values.ints.end() || f.readonly) continue;
    if (f.force_when && f.is_forced(type_val)) {
      // 强制值(箭矢:孔数=0/耐久度=-1/耐久度上限=-1),bypass clamp
      write_field(item_base, f, f.force_when->value);
    } else if (f.max_ref) {
      // 耐久度:与耐久度上限联动。
      // 上限为 0/-1 时强制保持一致(0 无法装备 / -1 永不损坏);
      // 其余情况下耐久度 ≤ 上限(改上限且新上限>原耐久度时补满到上限)。
      int v = it->second;
      if (cap_val && (*cap_val == 0 || *cap_val == -1)) {
        v = *cap_val;
      } else {
        int eff_max = cap_val ? *cap_val : (f.max ? *f.max : 254);
        if (cap_val && mem_cap && mem_dur && *cap_val != *mem_cap && *cap_val > *mem_dur) {
          v = *cap_val;
        } else {
          if (f.min && v < *f.min) v = *f.min;
          if (v > eff_max) v = eff_max;
        }
      }
      write_field(item_base, f, v);
    } else if (f.conditional) {
      // 弓箭数量:仅类型为箭/矢时写入
      if (type_val && std::find(f.conditional->values.begin(), f.conditional->values.end(),
                                *type_val) != f.conditional->values.end())
        write_field(item_base, f, f.clamp(it->second));
      // 否则不写入
    } else if (f.force_when) {
      // 有 force_when 但当前未强制:按普通字段 clamp 写入
      write_field(item_base, f, f.clamp(it->second));
    }
  }
}

void GameModder::write_field(uintptr_t item_base, const BasicFieldCfg& f, int v) {
  if (f.type == "word")
    mem_.write_word(item_base + f.offset, static_cast<uint16_t>(v & 0xFFFF));
  else
    mem_.write_u_int32(item_base + f.offset, static_cast<uint32_t>(v));
}
}  // namespace poq
