#pragma once

// 手撸 HTTP 服务器（零第三方依赖，只用 POSIX socket）
// 用途：把 CoreKV 的 Engine 暴露成 HTTP 接口，供外部（curl / agent 项目）调用。
//
// 支持命令（统一用 GET + 查询参数，最简单）：
//   GET /set?key=<k>&value=<v>    -> 写入，返回 "OK"
//   GET /get?key=<k>              -> 读取，返回 value（不存在返回 "NOT FOUND"）
//   GET /del?key=<k>              -> 删除，返回 "OK"
//
// 注意：本文件只在 Linux 上编译运行（POSIX socket）。Windows 的 MinGW 不支持这套 API。

#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <arpa/inet.h>

#include <string>
#include <unordered_map>

#include "corekv/engine.h"

namespace corekv {

// 一条解析好的 HTTP 请求
struct HttpRequest {
  std::string method;   // "GET" / "POST" ...
  std::string path;     // "/set" / "/get" / "/del"（不含 ? 后面的部分）
  // 查询参数：?key=a&value=1 -> {"key":"a", "value":"1"}
  std::unordered_map<std::string, std::string> query;
};

// HTTP 服务器：负责监听、接受连接、解析请求、调用 Engine、返回响应。
class HttpServer {
 public:
  // 构造函数：传入数据目录和监听端口
  HttpServer(const std::string& data_dir, int port);

  // 启动服务器：bind + listen + accept 循环，阻塞直到 Stop() 被调用
  void Run();

  // 停止服务器（关闭监听 socket）
  void Stop();

 private:
  // —— 以下方法你需要自己实现 ——

  // 创建 socket + bind + listen，返回监听 socket 的文件描述符。
  // 失败时返回 -1。
  int Listen();

  // 处理一个已 accept 的连接：读请求 -> 解析 -> 调 Engine -> 回响应 -> 关闭。
  // 参数 client_fd 是 accept 返回的连接文件描述符。
  void HandleConnection(int client_fd);

  // 从 fd 读完整的一个 HTTP 请求（含 body，如果有）。
  // 返回读到的原始字节串；连接断开或出错返回空串。
  std::string ReadRequest(int fd);

  // 解析原始 HTTP 请求字节串，填进 req。
  // 返回 true 表示解析成功；false 表示格式不合法。
  bool ParseRequest(const std::string& raw, HttpRequest* req);

  // 根据解析出的请求，调用 engine_ 执行命令，返回响应体（body）。
  std::string HandleCommand(const HttpRequest& req);

  // 把响应体包装成完整的 HTTP 响应（加状态行、Content-Length 等头），
  // 并 send 回客户端。返回发送是否成功。
  bool SendResponse(int fd, const std::string& body);

  // —— 成员 ——

  std::string data_dir_;   // 数据目录（传给 Engine）
  int port_;               // 监听端口
  int listen_fd_;          // 监听 socket 的 fd，-1 表示未启动

  std::unique_ptr<Engine> engine_;  // 底层 KV 引擎（常驻，整个进程生命周期复用）
};

// —— 以下辅助函数你也要自己实现（放在 stsr.cpp）——

// URL 解码：把 "%20" -> 空格、"%" + 两个 hex -> 一个字节（支持中文 UTF-8）。
// 例如 "%E4%B8%AD" -> 三个字节的 "中"。
std::string UrlDecode(const std::string& s);

// 解析查询字符串 "key=a&value=1" 成一个 map。
// 每个值先经过 UrlDecode。
std::unordered_map<std::string, std::string> ParseQuery(const std::string& query);

}  // namespace corekv
