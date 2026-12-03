#include <cstdlib>
#include <iostream>

#include "stsr.h"

int main(int argc, char* argv[]) {
  // 用法：corekv_server [数据目录] [端口]
  std::string data_dir = "./data";
  int port = 8080;

  if (argc >= 2) data_dir = argv[1];
  if (argc >= 3) port = std::atoi(argv[2]);

  corekv::HttpServer server(data_dir, port);
  server.Run();
  return 0;
}
