#pragma once

#include <string>

namespace corekv {

class Status {
 public:
  enum Code {
    kOk = 0,
    kNotFound,        // 键不存在
    kCorruption,      // 数据损坏
    kNotSupported,    // 不支持的操作
    kInvalidArgument, // 非法参数
    kIOError,         // 磁盘 I/O 错误
  };

  Status() : code_(kOk) {}
  Status(Code code, const std::string& msg) : code_(code), msg_(msg) {}

  bool ok() const { return code_ == kOk; }
  bool IsNotFound() const { return code_ == kNotFound; }
  bool IsCorruption() const { return code_ == kCorruption; }

  Code code() const { return code_; }
  const std::string& message() const { return msg_; }
  std::string ToString() const;

  static Status OK() { return Status(); }
  static Status NotFound(const std::string& msg) {
    return Status(kNotFound, msg);
  }
  static Status Corruption(const std::string& msg) {
    return Status(kCorruption, msg);
  }
  static Status IOError(const std::string& msg) {
    return Status(kIOError, msg);
  }
  static Status InvalidArgument(const std::string& msg) {
    return Status(kInvalidArgument, msg);
  }

 private:
  Code code_;
  std::string msg_;
};

}  // namespace corekv
