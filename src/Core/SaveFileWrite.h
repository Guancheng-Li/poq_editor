#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace poq {

struct SaveFileWriteOps {
  size_t (*write)(const void*, size_t, size_t, FILE*) = std::fwrite;
  int (*close)(FILE*) = std::fclose;
};

// Closing can fail while flushing buffered writes, and must follow even a short write.
inline bool write_save_bytes_and_close(FILE* stream, const std::vector<uint8_t>& bytes,
                                       const SaveFileWriteOps& ops) {
  const bool write_ok = ops.write(bytes.data(), 1, bytes.size(), stream) == bytes.size();
  const bool close_ok = ops.close(stream) == 0;
  return write_ok && close_ok;
}

}  // namespace poq
