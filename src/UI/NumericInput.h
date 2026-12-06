#pragma once

#include <cstddef>
#include <cstdint>

namespace poq {

enum class IntegerTextFormat { Decimal, Hexadecimal };

// Preserve text-buffer validation at existing save/execute handlers. Step buttons
// use the supplied bounds; manual input remains available for those handlers.
bool input_integer_text(const char* label, char* buffer, size_t buffer_size, int64_t minimum,
                        int64_t maximum, int64_t default_value = 0,
                        IntegerTextFormat format = IntegerTextFormat::Decimal,
                        bool* submitted = nullptr);

}  // namespace poq
