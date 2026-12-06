#pragma once

#include <windows.h>

#include <cstdio>
#include <exception>
#include <functional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "Native/ProcessMemory.h"
#include "Native/ProcessMemoryDetail.h"

namespace poq {

struct SummonCommandResult {
  std::string log;
  bool success = false;
};

// Only summon-owned bytes are saved. Scratch remains allocated until process exit:
// even after restoring the table, existing game objects may retain its strings.
class SummonSession {
public:
  struct Range {
    uintptr_t offset;
    int size;
    bool code;
  };

  std::string apply(ProcessMemory& memory, uintptr_t base, const char* module,
                    const std::vector<Range>& ranges,
                    const std::function<std::string()>& operation) {
    const auto actual_base = ProcessMemory::find_module_base(memory.target_pid(), module);
    if (!actual_base || *actual_base != base) {
      throw std::runtime_error("Summon module/version does not match the target address");
    }
    identify(memory, base);
    if (original_.empty()) {
      const auto references = load_references(memory, base, module, ranges);
      memory.run_while_suspended([&] {
        auto snapshot = read(memory, base, ranges);
        for (size_t index = 0; index < ranges.size(); ++index) {
          if (ranges[index].code && snapshot[index] != references[index]) {
            throw std::runtime_error("Summon patch rejected: original instruction mismatch");
          }
        }
        ranges_ = ranges;
        original_ = std::move(snapshot);
        expected_ = original_;
      });
    }
    if (ranges.size() != ranges_.size()) {
      throw std::runtime_error("Summon table layout changed; cancel the previous patch first");
    }
    for (size_t index = 0; index < ranges.size(); ++index) {
      if (ranges[index].offset != ranges_[index].offset ||
          ranges[index].size != ranges_[index].size || ranges[index].code != ranges_[index].code) {
        throw std::runtime_error("Summon patch layout changed");
      }
    }
    std::string result;
    memory.run_while_suspended([&] {
      require_expected(memory, base);
      const auto previous = expected_;
      try {
        restore_bytes(memory, base);
        result = operation();
        expected_ = read(memory, base, ranges_);
      } catch (...) {
        const auto failure = std::current_exception();
        // Capture partial writes so a failed rollback can still be retried safely.
        for (size_t index = 0; index < ranges_.size(); ++index) {
          try {
            expected_[index] = memory.read(base + ranges_[index].offset, ranges_[index].size);
          } catch (...) {
            // Attempt every owned restoration even if one read is unavailable.
          }
        }
        // A rejected refresh must preserve the previously working configuration.
        restore_bytes(memory, base, true, &previous);
        std::rethrow_exception(failure);
      }
    });
    return result;
  }

  std::string restore(ProcessMemory& memory, uintptr_t base) {
    identify(memory, base);
    if (original_.empty()) {
      return "No owned summon patches in this process.\n";
    }
    memory.run_while_suspended([&] {
      require_expected(memory, base);
      restore_bytes(memory, base);
    });
    ranges_.clear();
    original_.clear();
    expected_.clear();
    return "Summon patches and names restored to their original runtime bytes.\n";
  }

private:
  using Bytes = std::vector<unsigned char>;
  using Snapshot = std::vector<Bytes>;
  unsigned int pid_ = 0;
  unsigned long long creation_ = 0;
  uintptr_t base_ = 0;
  std::vector<Range> ranges_;
  Snapshot original_;
  Snapshot expected_;

  void identify(ProcessMemory& memory, uintptr_t base) {
    if (base == 0 || !memory.is_process_alive()) {
      throw std::runtime_error("Summon process is unavailable");
    }
    const auto identity = memory.process_creation_time();
    if (pid_ != memory.target_pid() || creation_ != identity || base_ != base) {
      pid_ = memory.target_pid();
      creation_ = identity;
      base_ = base;
      ranges_.clear();
      original_.clear();
      expected_.clear();
    }
  }

  static Snapshot read(ProcessMemory& memory, uintptr_t base, const std::vector<Range>& ranges) {
    Snapshot snapshot;
    snapshot.reserve(ranges.size());
    for (const auto& range : ranges) {
      snapshot.push_back(memory.read(base + range.offset, range.size));
    }
    return snapshot;
  }

  void require_expected(ProcessMemory& memory, uintptr_t base) const {
    if (read(memory, base, ranges_) != expected_) {
      throw std::runtime_error("Summon bytes changed externally; refusing to overwrite them");
    }
  }

  void restore_bytes(ProcessMemory& memory, uintptr_t base, bool force = false,
                     const Snapshot* destination = nullptr) {
    const auto& desired = destination == nullptr ? original_ : *destination;
    // Restore only changed ranges, retaining progress if a remote write fails.
    std::exception_ptr failure;
    for (size_t index = 0; index < ranges_.size(); ++index) {
      if (!force && expected_[index] == desired[index]) {
        continue;
      }
      const auto& range = ranges_[index];
      try {
        if (range.code) {
          memory.write_code(base + range.offset, desired[index]);
        } else {
          memory.write(base + range.offset, desired[index]);
        }
        expected_[index] = memory.read(base + range.offset, range.size);
        if (expected_[index] != desired[index]) {
          throw std::runtime_error("Summon restoration verification failed");
        }
      } catch (...) {
        if (!failure) {
          failure = std::current_exception();
        }
        try {
          expected_[index] = memory.read(base + range.offset, range.size);
        } catch (...) {
        }
      }
    }
    if (failure) {
      std::rethrow_exception(failure);
    }
  }

  static Snapshot load_references(ProcessMemory& memory, uintptr_t base, const char* module,
                                  const std::vector<Range>& ranges) {
    const auto path = ProcessMemory::find_module_path(memory.target_pid(), module);
    if (!path) {
      throw std::runtime_error("Summon module path unavailable");
    }
    FILE* file = _wfopen(mem_detail::utf8_to_wide(*path).c_str(), L"rb");
    if (file == nullptr) {
      throw std::runtime_error("Cannot read summon module reference");
    }
    Bytes bytes;
    unsigned char buffer[16384];
    size_t count = 0;
    while ((count = fread(buffer, 1, sizeof(buffer), file)) != 0) {
      bytes.insert(bytes.end(), buffer, buffer + count);
    }
    const bool failed = ferror(file) != 0;
    fclose(file);
    if (failed) {
      throw std::runtime_error("Cannot read summon module reference");
    }
    const auto word = [&](size_t offset) -> uint16_t {
      if (offset > bytes.size() || bytes.size() - offset < 2) {
        throw std::runtime_error("Invalid summon PE reference");
      }
      return static_cast<uint16_t>(bytes[offset] |
                                   (static_cast<unsigned int>(bytes[offset + 1]) << 8));
    };
    const auto dword = [&](size_t offset) -> uint32_t {
      return static_cast<uint32_t>(word(offset)) | (static_cast<uint32_t>(word(offset + 2)) << 16);
    };
    if (word(0) != 0x5a4d) {
      throw std::runtime_error("Invalid summon DOS header");
    }
    const size_t header = dword(0x3c);
    if (dword(header) != 0x4550 || word(header + 24) != 0x10b) {
      throw std::runtime_error("Summon requires a PE32 module");
    }
    const size_t optional = header + 24;
    const size_t sections = optional + word(header + 20);
    const auto file_offset = [&](uint32_t rva) -> size_t {
      for (size_t index = 0; index < word(header + 6); ++index) {
        const size_t section = sections + index * 40;
        const uint32_t start = dword(section + 12);
        if (rva >= start && rva - start < dword(section + 16)) {
          return static_cast<size_t>(dword(section + 20)) + rva - start;
        }
      }
      throw std::runtime_error("Summon reference RVA is not file backed");
    };
    std::vector<uint32_t> relocations;
    const uint32_t relocation_rva = dword(optional + 96 + 5 * 8);
    const uint32_t relocation_size = dword(optional + 100 + 5 * 8);
    for (uint32_t consumed = 0; (relocation_rva != 0u) && consumed < relocation_size;) {
      const size_t block = file_offset(relocation_rva + consumed);
      const uint32_t page = dword(block);
      const uint32_t length = dword(block + 4);
      if (length < 8 || length > relocation_size - consumed || ((length % 2) != 0u)) {
        throw std::runtime_error("Invalid summon relocation block");
      }
      for (uint32_t entry = 8; entry < length; entry += 2) {
        const uint16_t relocation = word(block + entry);
        if ((relocation >> 12) == IMAGE_REL_BASED_HIGHLOW) {
          relocations.push_back(page + (relocation & 0xfff));
        }
      }
      consumed += length;
    }
    const uint32_t delta = static_cast<uint32_t>(base) - dword(optional + 28);
    Snapshot references(ranges.size());
    for (size_t index = 0; index < ranges.size(); ++index) {
      const auto& range = ranges[index];
      if (!range.code) {
        continue;
      }
      // Include surrounding bytes: an operand relocation can straddle a patch range.
      const uint32_t start = static_cast<uint32_t>(range.offset) - 4;
      Bytes relocated(static_cast<size_t>(range.size) + 8);
      for (size_t position = 0; position < relocated.size(); ++position) {
        const size_t offset = file_offset(start + static_cast<uint32_t>(position));
        if (offset >= bytes.size()) {
          throw std::runtime_error("Truncated summon reference");
        }
        relocated[position] = bytes[offset];
      }
      for (uint32_t relocation : relocations) {
        if (relocation < start || relocation - start + 4 > relocated.size()) {
          continue;
        }
        const size_t position = relocation - start;
        uint32_t value = 0;
        for (unsigned int shift = 0; shift < 4; ++shift) {
          value |= static_cast<uint32_t>(relocated[position + shift]) << (shift * 8);
        }
        value += delta;
        for (unsigned int shift = 0; shift < 4; ++shift) {
          relocated[position + shift] = static_cast<unsigned char>(value >> (shift * 8));
        }
      }
      references[index] = Bytes(relocated.begin() + 4, relocated.end() - 4);
    }
    return references;
  }
};

}  // namespace poq
