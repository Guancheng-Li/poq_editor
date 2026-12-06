#pragma once

// `.use` 存档解析、对象树编辑与写回。
// 依据 docs/20261128_use_format_notes.md / docs/20261130_use_item_editor_design.md 实验结论:
//   - 外层: 长度字段与 payload 均按 0x59+i 逐字节 XOR。
//   - 内层: payload 内 DWORD 再 XOR 0xAAABACAD; 字符串长度相关编码(GBK)。
//   - 对象树: 类型 102(NPC)/103(玩家)有 3 组子对象, 其余 1 组; 节点尾附总长度。
// 解析后保留整棵树, 编辑只改节点 payload; 保存时按树重编码并整体替换根对象区,
// 因此既能做等长字段改写, 也支持名字/别名与词条节点的变长编辑。

#include <cstdint>
#include <string>
#include <vector>

namespace poq {

enum class UseFieldKind {
  Dword,  // 4 字节, ^0xAAABACAD
  Word,   // 仅低 16 位生效, 高 16 位保留原值
};

// 字段在人物 payload 内的一处定位(相对别名结束偏移 A)。
struct UseFieldPos {
  uint32_t rel = 0;   // 相对 A 的偏移
  UseFieldKind kind;  // 读/写宽度
};

// 一个可编辑字段: 可能是单位置, 也可能是双位置(生命上限/精气上限/六项基础属性)。
struct UseFieldDef {
  const char* key;    // 内部标识
  const char* label;  // UTF-8 界面标签
  int64_t min;
  int64_t max;
  std::vector<UseFieldPos> positions;
};

// 解析后的对象树节点。payload 是"半解码"内容: 外层 0x59+i 已去除, 内层 DWORD
// 仍与 0xAAABACAD 异或; 编辑只改 payload, 保存时整棵树重新编码。
struct UseNode {
  int kind = 0;
  std::string name;      // 姓名字段(GBK 解码后的 UTF-8)
  std::string alias;     // 别名字段
  size_t name_off = 0;   // 姓名值(长度前缀)在 payload 内的偏移
  size_t alias_off = 0;  // 别名值在 payload 内的偏移
  size_t a = 0;          // 别名结束偏移: 固定字段偏移都相对它
  std::vector<uint8_t> payload;
  std::vector<UseNode> children;       // 各组子对象按顺序展开
  std::vector<uint32_t> group_counts;  // 每组子对象数(102/103 三组, 其余一组)

  uint32_t payload_size() const { return static_cast<uint32_t>(payload.size()); }
};

// 一名队伍成员。path 是从根节点开始的下标链(队长为空), 指向对象树中的角色节点。
// payload_start/payload_len/a 是解析时的位置, 仅用于诊断; 变长编辑后不再代表当前位置。
struct UseMember {
  std::string name;
  std::string alias;
  int kind = 0;
  std::vector<int> path;
  size_t payload_start = 0;
  uint32_t payload_len = 0;
  size_t a = 0;
};

struct UseScene {
  std::vector<uint8_t> buf;  // 最近一次解析/写盘的文件字节(保存时按对象树重新生成)
  size_t root_start = 0;     // 根对象在 buf 内的起点
  size_t root_len = 0;       // 解析时的根对象长度(重编码后可能变化)
  UseNode root;
  // [0]=队长(根对象), 其余=第二组中来源模板为队友的人物, 保持对象路径顺序。
  // 第二组还含刺客/善翼/召唤物等 NPC 记录, 不在此列表中。
  std::vector<UseMember> members;
};

class UseFile {
public:
  // 解析 .use 并收集队伍成员。失败返回 false 并填 err。
  static bool load(const std::string& path, UseScene& out, std::string& err);
  // 从内存字节解析(结构复验用)。
  static bool load_from_buf(const std::vector<uint8_t>& buf, UseScene& out, std::string& err);
  // 按 path 取对象树节点; 越界返回 nullptr。
  static const UseNode* node_at(const UseScene& s, const std::vector<int>& path);
  static UseNode* node_at(UseScene& s, const std::vector<int>& path);
  // Atomic identity edit; membership and UI selection are identified by path, never name.
  // Rejects embedded NUL, lossy GBK conversion and strings exceeding the parser limit.
  static bool write_member_identity(UseScene& scene, const UseMember& member,
                                    const std::string& name, const std::string& alias,
                                    std::string& err);
  // 读某队员某字段当前值(decode 后的有符号值; word 取低 16 位)。
  static bool read_field(const UseScene& s, const UseMember& m, size_t def_index, int64_t* out);
  // 改写某队员某字段(双位置同时写)。失败返回 false。
  static bool write_field(UseScene& s, const UseMember& m, size_t def_index, int64_t value);
  // 队伍共享金钱: 读取队长 A+0x2c。
  static bool read_money(const UseScene& s, int64_t* out);
  static bool write_money(UseScene& s, int64_t value);
  // 前 22 项索引保持不变(20=职业, 21=性别); 后接 18 项攻防数值。
  static const std::vector<UseFieldDef>& field_defs();
  // 把对象树重编码成完整文件字节(含头部与尾部根长度复读)。
  static bool serialize(const UseScene& s, std::vector<uint8_t>* out, std::string& err);
  // 打开存档时按时间戳备份: 生成 <源路径>.YYMMDDHHMMSS.bak 并返回路径。
  // 例: 2026-11-30 16:24:11 -> xxx.use.261130162411.bak。不覆盖任何已有 *.bak;
  // 同一秒内重复备份同一个文件会覆盖上一份同名快照(内容同刻, 无差别)。
  static bool backup_with_timestamp(const std::wstring& source_path, std::wstring* backup_path);
  // 原子写盘: 先按树重编码并结构复验, 再写临时文件并替换。失败不损坏原文件。
  // written(非空) 收到"本次实际写出并已落盘的字节", 调用方据此更新下次比较基准,
  // 避免再从磁盘重读(重读窗口内若游戏重存, 基准就会配错)。
  static bool save(const std::string& path, const UseScene& s, std::string& err,
                   std::vector<uint8_t>* written = nullptr);

  // ---- 半解码 payload 的读写工具(供 UseItem 复用) ----
  // 读/写 payload 内相对偏移 off 的 dword(自动 ^0xAAABACAD)。
  static bool read_inner_dword(const UseNode& node, size_t off, uint32_t* out);
  static bool write_inner_dword(UseNode& node, size_t off, uint32_t value);
  // 解码 payload 内偏移 off 的字符串(长度含结尾 NUL, GBK -> UTF-8)。
  static bool read_inner_string(const UseNode& node, size_t off, std::string* text, size_t* next);
  // 把 payload 内字符串替换成 text(UTF-8; 自动转 GBK 并按原编码规则写入, 允许变长)。
  static bool write_inner_string(UseNode& node, size_t off, const std::string& text);
  // 按 payload 头部重新解析 name/alias 偏移与 A(字符串变长后调用)。
  static bool refresh_header(UseNode& node);
  // kind==101 的节点首尾各有一个 payload 长度字段, 内容变化后同步。
  static void sync_item_lengths(UseNode& node);
};
}  // namespace poq
