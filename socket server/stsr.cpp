#include "stsr.h"


#include <cerrno>
#include <cstring>
#include <iostream>
#include <sstream>

namespace corekv {

// ------------------------------------------------------------------
// 构造 / 生命周期
// ------------------------------------------------------------------
HttpServer::HttpServer(const std::string& data_dir, int port)
    : data_dir_(data_dir),
      port_(port),
      listen_fd_(-1),
      engine_(std::make_unique<Engine>(data_dir)) {}

int HttpServer::Listen() {
  int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    std::cerr << "socket() failed: " << std::strerror(errno) << "\n";
    return -1;
  }

  // 允许地址复用，避免重启时 bind 失败
  int opt = 1;
  if (::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0) {
    std::cerr << "setsockopt() failed: " << std::strerror(errno) << "\n";
    ::close(fd);
    return -1;
  }

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  addr.sin_port = htons(static_cast<uint16_t>(port_));

  if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
    std::cerr << "bind() failed: " << std::strerror(errno) << "\n";
    ::close(fd);
    return -1;
  }

  if (::listen(fd, 128) < 0) {
    std::cerr << "listen() failed: " << std::strerror(errno) << "\n";
    ::close(fd);
    return -1;
  }

  return fd;
}

void HttpServer::Run() {
  listen_fd_ = Listen();
  if (listen_fd_ < 0) {
    std::cerr << "HttpServer: failed to listen on port " << port_ << "\n";
    return;
  }
  std::cout << "HttpServer: listening on port " << port_ << "\n";

  while (true) {
    sockaddr_in client_addr{};
    socklen_t client_len = sizeof(client_addr);
    int client_fd =
        ::accept(listen_fd_, reinterpret_cast<sockaddr*>(&client_addr), &client_len);
    if (client_fd < 0) {
      if (errno == EINTR) continue;   // 被信号打断，重试
      if (errno == EBADF || errno == EINVAL) break;  // listen_fd_ 已被 Stop 关闭
      continue;
    }
    HandleConnection(client_fd);
  }
}

void HttpServer::Stop() {
  if (listen_fd_ >= 0) {
    ::close(listen_fd_);
    listen_fd_ = -1;
  }
}

// ------------------------------------------------------------------
// 读取一个完整的 HTTP 请求（头 + body）
// ------------------------------------------------------------------
std::string HttpServer::ReadRequest(int fd) {
  std::string buf;
  char tmp[4096];

  while (true) {
    // 已经读到完整的头了吗？
    size_t header_end = buf.find("\r\n\r\n");
    if (header_end != std::string::npos) {
      // 解析 Content-Length（大小写兼容）
      size_t content_length = 0;
      size_t pos = buf.find("Content-Length:");
      if (pos == std::string::npos) pos = buf.find("content-length:");
      if (pos != std::string::npos && pos < header_end) {
        size_t vstart = pos + std::strlen("Content-Length:");
        while (vstart < buf.size() &&
               (buf[vstart] == ' ' || buf[vstart] == '\t')) {
          ++vstart;
        }
        size_t vend = buf.find("\r\n", vstart);
        if (vend != std::string::npos) {
          content_length = std::stoul(buf.substr(vstart, vend - vstart));
        }
      }

      size_t total = header_end + 4 + content_length;
      if (buf.size() >= total) return buf;
    }

    ssize_t n = ::recv(fd, tmp, sizeof(tmp), 0);
    if (n <= 0) {
      // n == 0：对端关闭；n < 0：出错
      return std::string();
    }
    buf.append(tmp, static_cast<size_t>(n));
  }
}

// ------------------------------------------------------------------
// 解析请求行
// ------------------------------------------------------------------
bool HttpServer::ParseRequest(const std::string& raw, HttpRequest* req) {
  size_t line_end = raw.find("\r\n");
  if (line_end == std::string::npos) return false;

  std::string request_line = raw.substr(0, line_end);
  std::istringstream iss(request_line);
  std::string version;
  if (!(iss >> req->method >> req->path >> version)) return false;

  // 分离 query：/set?key=a&value=1
  size_t q = req->path.find('?');
  if (q != std::string::npos) {
    std::string query_str = req->path.substr(q + 1);
    req->path = req->path.substr(0, q);
    req->query = ParseQuery(query_str);
  }
  return true;
}

// ------------------------------------------------------------------
// 按 path 分发到 Engine
// ------------------------------------------------------------------
std::string HttpServer::HandleCommand(const HttpRequest& req) {
  const auto& q = req.query;

  auto find_param = [&](const char* name) -> std::string {
    auto it = q.find(name);
    return it == q.end() ? std::string() : it->second;
  };

  if (req.path == "/set") {
    std::string key = find_param("key");
    std::string value = find_param("value");
    if (key.empty()) return "ERROR: missing key";
    Status s = engine_->Put(key, value);
    return s.ok() ? "OK" : ("ERROR: " + s.ToString());
  }

  if (req.path == "/get") {
    std::string key = find_param("key");
    if (key.empty()) return "ERROR: missing key";
    std::string value;
    Status s = engine_->Get(key, &value);
    if (s.ok()) return value;
    if (s.IsNotFound()) return "NOT FOUND";
    return "ERROR: " + s.ToString();
  }

  if (req.path == "/del") {
    std::string key = find_param("key");
    if (key.empty()) return "ERROR: missing key";
    Status s = engine_->Delete(key);
    if (s.ok()) return "OK";
    if (s.IsNotFound()) return "NOT FOUND";
    return "ERROR: " + s.ToString();
  }

  return "ERROR: unknown command";
}

// ------------------------------------------------------------------
// 写响应
// ------------------------------------------------------------------
bool HttpServer::SendResponse(int fd, const std::string& body) {
  std::ostringstream oss;
  oss << "HTTP/1.1 200 OK\r\n"
      << "Content-Type: text/plain; charset=utf-8\r\n"
      << "Content-Length: " << body.size() << "\r\n"
      << "Connection: close\r\n"
      << "\r\n"
      << body;
  std::string resp = oss.str();

  size_t sent = 0;
  while (sent < resp.size()) {
    ssize_t n = ::send(fd, resp.data() + sent, resp.size() - sent, 0);
    if (n <= 0) return false;
    sent += static_cast<size_t>(n);
  }
  return true;
}

// ------------------------------------------------------------------
// 处理一个连接
// ------------------------------------------------------------------
void HttpServer::HandleConnection(int client_fd) {
  std::string raw = ReadRequest(client_fd);
  HttpRequest req;

  std::string body;
  if (raw.empty() || !ParseRequest(raw, &req)) {
    body = "ERROR: bad request";
  } else {
    body = HandleCommand(req);
  }
  SendResponse(client_fd, body);
  ::close(client_fd);
}

// ------------------------------------------------------------------
// 辅助函数
// ------------------------------------------------------------------
std::string UrlDecode(const std::string& s) {
  std::string result;
  result.reserve(s.size());

  auto hexval = [](char ch) -> int {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
  };

  for (size_t i = 0; i < s.size(); ++i) {
    char c = s[i];
    if (c == '+') {
      result.push_back(' ');
    } else if (c == '%' && i + 2 < s.size()) {
      int hi = hexval(s[i + 1]);
      int lo = hexval(s[i + 2]);
      if (hi >= 0 && lo >= 0) {
        result.push_back(static_cast<char>((hi << 4) | lo));
        i += 2;
      } else {
        result.push_back('%');  // 非法转义，原样保留
      }
    } else {
      result.push_back(c);
    }
  }
  return result;
}

std::unordered_map<std::string, std::string> ParseQuery(const std::string& query) {
  std::unordered_map<std::string, std::string> result;

  size_t start = 0;
  while (start <= query.size()) {
    size_t amp = query.find('&', start);
    size_t end = (amp == std::string::npos) ? query.size() : amp;

    if (end > start) {
      std::string pair = query.substr(start, end - start);
      size_t eq = pair.find('=');
      if (eq != std::string::npos) {
        std::string k = UrlDecode(pair.substr(0, eq));
        std::string v = UrlDecode(pair.substr(eq + 1));
        result[k] = v;
      } else {
        // 无 '=' 时当作 key（value 为空）
        result[UrlDecode(pair)] = std::string();
      }
    }

    if (amp == std::string::npos) break;
    start = amp + 1;
  }
  return result;
}

}  // namespace corekv