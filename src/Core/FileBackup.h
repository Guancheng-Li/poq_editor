#pragma once

#include <string>

namespace poq {

/// 统一的"编辑前备份"实现。所有会改写用户文件的入口(use 存档 / gam 存档 /
/// H2 加解密, 含整目录批量)都必须走这里, 保证备份名与行为一致。
///
/// 命名规则: 原文件名(含扩展名) + "." + YYYYMMDDHHMMSS + ".bak"。
/// 例: 2026-11-30 20:55:40 打开 player_01.use
///     -> player_01.use.20261130205540.bak
/// 时间戳在扩展名之后, 因此不会与用户自己的 xxx.use.bak 撞名。
namespace FileBackup {

/// 备份时间戳(本地时间, 14 位): "20261130205540"。
std::string timestamp_text();

/// 由源文件路径推出备份路径(不含目录切换副作用)。只做字符串拼接, 不碰磁盘。
std::wstring make_backup_path(const std::wstring& source_path);

/// 复制 source_path -> make_backup_path(source_path)。
/// 成功时 backup_path(非空指针)收到实际使用的路径。
/// 已存在同名备份时不覆盖(bFailIfExists), 返回 false —— 同一秒内重复打开同一文件
/// 属于异常情况, 宁可报失败也不覆盖刚生成的那份。
bool create_backup(const std::wstring& source_path, std::wstring* backup_path);

}  // namespace FileBackup

}  // namespace poq
