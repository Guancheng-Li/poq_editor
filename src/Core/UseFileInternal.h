#pragma once

#include "Core/SaveFileWrite.h"
#include "Core/UseFile.h"

namespace poq::usefile_detail {

bool save_with_write_ops(const std::string& path, const UseScene& scene, std::string& err,
                         std::vector<uint8_t>* written, const SaveFileWriteOps& ops);

}  // namespace poq::usefile_detail
