#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "Core/ItemProperty.h"
#include "Core/JsonTemplate.h"
#include "Core/OffsetsConfig.h"
#include "Native/ProcessMemory.h"

namespace poq {

/// 秦殇物品内存修改核心(对应 Python 的 game_modder.py)。
///
/// - Capture the object passed to the game's specific SetInt("UI_Pos", value) call.
/// - Prepare capture after connecting, before the player picks up the item.
///   Read snapshots the existing event; it never clears or freezes event tracking.
/// - 物品基址 = cur_item 槽的值 + item_base_adjust(默认 0,无 -0xF0 调整)。
/// - 基础属性:物品基址 + 偏移。
/// - 非固定属性:链表,头指针在 [物品基址 + attr_list.head_offset],节点字段见
///   AttrListCfg(next/id/color/precent/value 等)。新增节点从编辑器自管理的动态节点池
///   (VirtualAllocEx)里按 slot_size 分配槽位,游戏不认识这块内存、不会 free。
class GameModder {
public:
  explicit GameModder(OffsetsConfig config) : config_(std::move(config)) {}
  GameModder(const GameModder&) = delete;
  GameModder& operator=(const GameModder&) = delete;

  const OffsetsConfig& config() const { return config_; }
  OffsetsConfig& config() { return config_; }
  ProcessMemory& mem() { return mem_; }
  /// 当前打开的进程 PID(0 = 未打开;角色定位等需要按 pid 查模块基址)。
  unsigned int pid() const { return pid_; }

  /// 是否已注入(cur_item 槽地址非 0)。
  bool is_injected() const { return cur_item_addr_ != 0; }
  /// cur_item 槽地址(0 = 未注入)。
  uintptr_t cur_item_slot_addr() const { return cur_item_addr_; }
  /// hook 指令地址。
  uintptr_t hook_addr() const { return hook_addr_; }

  /// 连接目标进程, 使人物和其他内存功能可用;不检查道具 hook 或手持物品。
  /// Throws std::runtime_error: 打开失败或旧进程注入无法安全还原。
  void initialize(unsigned int pid);

  /// Prepare/reuse position-event capture without discarding its current object.
  /// Call after initialize, before the player picks up an item. Failure keeps the connection.
  void begin_item_capture();

  /// Check whether the position call is redirected to this editor's capture code.
  bool is_hook_injected(unsigned int pid);

  /// Restore the verified native CALL and close the handle. Remote wrappers remain allocated
  /// until the game exits, so a setter that is already running can return safely.
  // close() 结果: hook 是否已还原、cave/节点池是否已释放。
  // 不变量(计划 P0): 只要 hook 仍指向 cave, cave 绝不能被释放。
  struct CloseResult {
    bool hook_restored = true;   // hook 字节已写回并读回校验通过(非自注入时为 true)
    bool cave_freed = true;      // code cave 已释放
    bool cave_retained = false;  // An in-flight call may still return through this allocation.
    bool pool_freed = true;      // 词条节点池已释放
    bool pool_retained = false;  // Live items still reference it; target process owns its lifetime.
    bool process_exited = false;  // 目标进程已退出(远程内存随进程释放, 无需再管)
    std::string error;            // 失败原因(有内容表示需要提示用户)
  };
  /// 关闭并还原注入。正常路径会抛异常报告失败(除非进程已退出);
  /// 析构/兜底请用 close_no_throw()。
  CloseResult close();
  /// 不抛异常的关闭(析构兜底): 失败只记录到 last_close_error()。
  void close_no_throw();
  /// 同 close_no_throw, 但把结果交回调用方(退出路径要记录失败原因)。
  CloseResult close_no_throw_result();
  /// 最近一次关闭失败的原因(close_no_throw/close 失败时填充)。
  const std::string& last_close_error() const { return last_close_error_; }

  /// 读取 cur_item 槽 = 当前物品指针(0 表示当前无物品)。
  uintptr_t get_item_pointer();

  struct ItemTarget {
    uintptr_t base = 0;
    uint64_t session = 0;
    uint32_t capture_serial = 0;
    uint32_t position = 0;
    std::array<uint32_t, 4> identity{};
  };
  ItemTarget capture_item_target();
  void require_item_target(const ItemTarget& target);

  /// 物品基址 = 物品指针 + item_base_adjust(默认 0)。
  ///
  /// Throws std::runtime_error: 当前无物品(指针 0/0xFFFFFFFF)。
  uintptr_t get_item_base();

  /// 读取所有基础属性,返回 BasicState。
  ///
  /// dword/word/enum 返回 int;string_ptr 返回 UTF-8 字符串或 "未知物品"。
  /// 弓箭数量在类型非箭/矢时返回 -1;类型为箭/矢(13/14)时:孔数=0、耐久度=-1、
  /// 耐久度上限=-1(force_when)。
  BasicState read_basic_fields(uintptr_t item_base);

  /// 写入基础属性。BasicState 键为 label,值为 int(或 string_ptr 的 UTF-8 字符串)。
  /// 只读字段忽略。校验:clamp 到 [min,max];耐久度与上限联动——上限为 0/-1 时
  /// 耐久度强制一致(0 无法装备 / -1 永不损坏),否则耐久度 <= 上限且改上限、
  /// 新上限>原耐久度时写入耐久度=新上限;弓箭数量仅类型∈{13,14}时写入;
  /// 类型∈{13,14}(箭/矢)时:孔数=0、耐久度=-1、耐久度上限=-1(强制值,bypass clamp)。
  void write_basic_fields(uintptr_t item_base, const BasicState& values);

  /// 遍历链表读取所有非固定属性。
  std::vector<ItemProperty> read_attributes(uintptr_t item_base);

  /// 把属性写回链表。返回 (写入条数, 跳过条数)。
  ///
  /// 安全策略(对齐原版修改器):
  /// - 现有节点:只改字段值 + 自愈(哨兵/标志);prev 不写(原生链表 prev 全 0)。
  /// - 删除(行数 < 节点数):真正从链表移除(新末尾 next=0;空列表则 head=0)。
  ///   Detached pool nodes remain allocated while the game process is alive.
  /// - 新增(行数 > 节点数):从节点池(动态 VirtualAllocEx,槽 0x40 对齐 web.ct)
  ///   找全 0 的空闲槽,按节点布局写入并挂到链表尾。找不到空闲槽则跳过该行。
  /// - 仅当原链表读全(尾部 next==0 或空链表)才追加,避免覆盖未读到的 next。
  std::pair<int, int> write_attributes(uintptr_t item_base, const std::vector<ItemProperty>& props);

  /// Rotate a published pool without invalidating live item references; clear an unpublished pool.
  /// Returns false if no pool exists or clearing fails.
  bool reset_pool();

  /// 内存查看:读取 addr 处 size 字节。
  std::vector<unsigned char> read_memory_dump(uintptr_t addr, int size);

private:
  void reset_state();
  bool last_close_failed_ = false;  // 上次关闭未能完全还原
  std::string last_close_error_;    // 上次关闭失败原因
  void ensure_injection();
  std::array<uint32_t, 3> read_capture_record();

  // 节点池:动态分配池(VirtualAllocEx,惰性分配一次,槽位按 attr_list.slot_size)
  std::pair<uintptr_t, uint32_t> pool_cfg();
  bool is_pool_node(uintptr_t addr);

  std::string read_string_field(uintptr_t item_base, const BasicFieldCfg& f);
  void write_string_field(uintptr_t item_base, const BasicFieldCfg& f, const std::string& text);

  std::vector<uintptr_t> read_node_addrs(uintptr_t item_base);
  void write_node(uintptr_t addr, const ItemProperty& p);
  void normalize_node(uintptr_t addr);
  uintptr_t find_free_static_node(const std::set<uintptr_t>& used);

  static int clamp(const BasicFieldCfg& f, int v) { return f.clamp(v); }
  void write_field(uintptr_t item_base, const BasicFieldCfg& f, int v);

  OffsetsConfig config_;
  ProcessMemory mem_;
  unsigned int pid_ = 0;
  uintptr_t hook_addr_ = 0;
  uintptr_t cur_item_addr_ = 0;  // cur_item 槽地址
  uintptr_t capture_serial_addr_ = 0;
  uint64_t item_session_ = 0;
  uintptr_t alloc_base_ = 0;     // 自注入分配的基址(用于释放)
  uintptr_t pool_base_ = 0;      // 动态节点池基址
  uint32_t pool_size_ = 0;       // 动态节点池大小
  bool pool_published_ = false;  // Linked nodes must outlive the editor until game process exit.
  std::vector<unsigned char> orig_bytes_;  // 自注入前 hook 处原始 5 字节(用于还原)
};

}  // namespace poq
