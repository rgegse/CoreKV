// ============================================================================
// Status 实现
// ============================================================================

#include "corekv/status.h"

namespace corekv {

std::string Status::ToString() const {
  const char* name = "OK";
  switch (code_) {
    case kOk:             name = "OK"; break;
    case kNotFound:       name = "NotFound"; break;
    case kCorruption:     name = "Corruption"; break;
    case kNotSupported:   name = "NotSupported"; break;
    case kInvalidArgument: name = "InvalidArgument"; break;
    case kIOError:        name = "IOError"; break;
  }
  std::string result(name);
  if (!msg_.empty()) {
    result += ": ";
    result += msg_;
  }
  return result;
}

}  // namespace corekv
