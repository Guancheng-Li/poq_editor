#include "UI/UiBackupClose.h"

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

#include "UI/UiText.h"

namespace poq {
namespace {

struct OpenBackup {
  std::wstring src;
  std::wstring bak;
  uint64_t size = 0;
  uint64_t mtime = 0;
};

std::vector<OpenBackup> open_backups;
bool exit_asked = false;
bool exit_ask_pending = false;

bool stat_file(const std::wstring& path, uint64_t& size, uint64_t& mtime) {
  WIN32_FILE_ATTRIBUTE_DATA attributes{};
  if (::GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attributes) == FALSE) {
    return false;
  }
  size = (static_cast<uint64_t>(attributes.nFileSizeHigh) << 32) | attributes.nFileSizeLow;
  mtime = (static_cast<uint64_t>(attributes.ftLastWriteTime.dwHighDateTime) << 32) |
          attributes.ftLastWriteTime.dwLowDateTime;
  return true;
}

// ---- MD5(RFC 1321)精简实现(只用于备份比对, 不依赖外部程序) ----
struct Md5Ctx {
  uint32_t a = 0x67452301u, b = 0xefcdab89u, c = 0x98badcfeu, d = 0x10325476u;
  uint64_t len = 0;  // 已输入字节数
  unsigned char buf[64]{};
  size_t n = 0;  // buf 内已缓冲字节数
};
const uint32_t kMd5K[64] = {
    0xd76aa478u, 0xe8c7b756u, 0x242070dbu, 0xc1bdceeeu, 0xf57c0fafu, 0x4787c62au, 0xa8304613u,
    0xfd469501u, 0x698098d8u, 0x8b44f7afu, 0xffff5bb1u, 0x895cd7beu, 0x6b901122u, 0xfd987193u,
    0xa679438eu, 0x49b40821u, 0xf61e2562u, 0xc040b340u, 0x265e5a51u, 0xe9b6c7aau, 0xd62f105du,
    0x02441453u, 0xd8a1e681u, 0xe7d3fbc8u, 0x21e1cde6u, 0xc33707d6u, 0xf4d50d87u, 0x455a14edu,
    0xa9e3e905u, 0xfcefa3f8u, 0x676f02d9u, 0x8d2a4c8au, 0xfffa3942u, 0x8771f681u, 0x6d9d6122u,
    0xfde5380cu, 0xa4beea44u, 0x4bdecfa9u, 0xf6bb4b60u, 0xbebfbc70u, 0x289b7ec6u, 0xeaa127fau,
    0xd4ef3085u, 0x04881d05u, 0xd9d4d039u, 0xe6db99e5u, 0x1fa27cf8u, 0xc4ac5665u, 0xf4292244u,
    0x432aff97u, 0xab9423a7u, 0xfc93a039u, 0x655b59c3u, 0x8f0ccc92u, 0xffeff47du, 0x85845dd1u,
    0x6fa87e4fu, 0xfe2ce6e0u, 0xa3014314u, 0x4e0811a1u, 0xf7537e82u, 0xbd3af235u, 0x2ad7d2bbu,
    0xeb86d391u};
const int kMd5S[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                       5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                       4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                       6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
inline uint32_t md5_rotl(uint32_t x, int c) {
  return (x << c) | (x >> (32 - c));
}

void md5_block(Md5Ctx& ctx, const unsigned char* p) {
  uint32_t m[16];
  std::memcpy(m, p, 64);  // x86 小端: 直接按 dword 解释, 省掉 64 次移位拼接
  uint32_t a = ctx.a, b = ctx.b, c = ctx.c, d = ctx.d;
  for (int i = 0; i < 64; ++i) {
    uint32_t f;
    int g;
    if (i < 16) {
      f = (b & c) | (~b & d);
      g = i;
    } else if (i < 32) {
      f = (d & b) | (~d & c);
      g = (5 * i + 1) & 15;
    } else if (i < 48) {
      f = b ^ c ^ d;
      g = (3 * i + 5) & 15;
    } else {
      f = c ^ (b | ~d);
      g = (7 * i) & 15;
    }
    f += a + kMd5K[i] + m[g];
    a = d;
    d = c;
    c = b;
    b += md5_rotl(f, kMd5S[i]);
  }
  ctx.a += a;
  ctx.b += b;
  ctx.c += c;
  ctx.d += d;
}

void md5_update(Md5Ctx& ctx, const void* data, size_t n) {
  const auto* p = static_cast<const unsigned char*>(data);
  ctx.len += n;
  // 缓冲区空时直接从输入按 64B 整块处理, 不走 memcpy(否则大文件要逐块小拷贝, 很慢)
  if (ctx.n == 0) {
    while (n >= 64) {
      md5_block(ctx, p);
      p += 64;
      n -= 64;
    }
  }
  while (n > 0) {
    size_t take = 64 - ctx.n;
    if (take > n) {
      take = n;
    }
    std::memcpy(ctx.buf + ctx.n, p, take);
    ctx.n += take;
    p += take;
    n -= take;
    if (ctx.n == 64) {
      md5_block(ctx, ctx.buf);
      ctx.n = 0;
    }
  }
}

void md5_final(Md5Ctx& ctx, unsigned char out[16]) {
  uint64_t bits = ctx.len * 8;
  unsigned char lb[8];
  // padding: 0x80 之后补零到 (56 mod 64) —— 一次喂完(原来逐字节调 Update 最多 63 次)
  size_t pad_len = (ctx.n < 56) ? (56 - ctx.n) : (120 - ctx.n);
  unsigned char pad[128];
  pad[0] = 0x80;
  if (pad_len > 1) {
    std::memset(pad + 1, 0, pad_len - 1);
  }
  md5_update(ctx, pad, pad_len);
  for (int i = 0; i < 8; ++i) {
    lb[i] = static_cast<unsigned char>((bits >> (8 * i)) & 0xFF);
  }
  md5_update(ctx, lb, 8);
  uint32_t v[4] = {ctx.a, ctx.b, ctx.c, ctx.d};
  for (int i = 0; i < 4; ++i) {
    for (int j = 0; j < 4; ++j) {
      out[4 * i + j] = static_cast<unsigned char>((v[i] >> (8 * j)) & 0xFF);
    }
  }
}

std::string md5_file_hex(const std::wstring& path) {
  FILE* f = _wfopen(path.c_str(), L"rb");
  if (f == nullptr) {
    return "";
  }
  Md5Ctx ctx;
  std::vector<unsigned char> buf(1u << 16);
  size_t n;
  while ((n = std::fread(buf.data(), 1, buf.size(), f)) > 0) {
    md5_update(ctx, buf.data(), n);
  }
  std::fclose(f);
  unsigned char dig[16];
  md5_final(ctx, dig);
  static const char* kHex = "0123456789abcdef";
  std::string s;
  for (int i = 0; i < 16; ++i) {
    s.push_back(kHex[dig[i] >> 4]);
    s.push_back(kHex[dig[i] & 15]);
  }
  return s;
}

// 先比较大小和修改时间，变化时才用 MD5 比较内容。
int cleanup_unchanged_backups() {
  int removed = 0;
  for (const auto& rec : open_backups) {
    if (rec.src.empty() || rec.bak.empty()) {
      continue;
    }
    if (::GetFileAttributesW(rec.bak.c_str()) == INVALID_FILE_ATTRIBUTES) {
      continue;
    }
    uint64_t cur_size = 0, cur_mtime = 0;
    if (!stat_file(rec.src, cur_size, cur_mtime)) {
      continue;  // 原文件没了: 留着备份
    }
    if (cur_size == rec.size && cur_mtime == rec.mtime) {
      if (::DeleteFileW(rec.bak.c_str()) != FALSE) {
        ++removed;
      }
      continue;
    }
    // 动过了: 再算 MD5(可能只是被重存了同样的内容)
    std::string hs = md5_file_hex(rec.src), hb = md5_file_hex(rec.bak);
    if (!hs.empty() && hs == hb && ::DeleteFileW(rec.bak.c_str()) != FALSE) {
      ++removed;
    }
  }
  open_backups.clear();
  return removed;
}

}  // namespace

void track_backup(const std::wstring& source, const std::wstring& backup) {
  OpenBackup record;
  record.src = source;
  record.bak = backup;
  stat_file(source, record.size, record.mtime);
  open_backups.push_back(std::move(record));
}

bool allow_window_close() {
  if (open_backups.empty() || exit_asked) {
    return true;
  }
  exit_asked = true;
  exit_ask_pending = true;
  return false;
}

void poll_backup_close_prompt() {
  if (!exit_ask_pending) {
    return;
  }
  exit_ask_pending = false;
  std::string question = "本次打开生成了 " + std::to_string(open_backups.size()) +
                         " 个备份文件。\n要用 MD5 校验清理掉其中\"没改动过\"的备份吗？\n"
                         "（校验要把文件读一遍，可能卡顿几秒；改过的备份会保留）";
  msg_box_ask_ex("退出前清理备份", question, "是", "否", "取消退出", [](int choice) {
    if (choice == 2) {
      exit_asked = false;
      return;
    }
    if (choice == 0) {
      cleanup_unchanged_backups();
    }
    ::PostQuitMessage(0);
  });
}

}  // namespace poq
