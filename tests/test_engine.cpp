// ============================================================================
// Engine 单元测试
//
// 验收标准：
//   1. Put / Get 基本读写
//   2. 覆盖写（Put 同名 key 两次，读到新值）
//   3. Delete 后 Get 返回 NotFound
//   4. flush 后数据仍可读（数据持久化到 SSTable）
//   5. 重启（重新构造 Engine）后数据仍在（WAL + Manifest 恢复）
// ============================================================================

#include <cstdio>
#include <string>

#include "corekv/engine.h"
#include "test_framework.h"

using corekv::Engine;
using corekv::Status;

namespace {

// 清理一个测试目录下的所有文件
void CleanDir(const std::string& dir) {
  // 删除已知的引擎产物文件
  std::remove((dir + "/wal.log").c_str());
  std::remove((dir + "/manifest.log").c_str());
  // 删除 sst 文件（编号 1..64 足够测试用）
  for (int i = 1; i <= 64; ++i) {
    std::string fn = dir + "/" + std::to_string(i) + ".sst";
    std::remove(fn.c_str());
  }
}

}  // namespace

TEST(Engine_PutGet) {
  const std::string dir = "./t_engine1";
  CleanDir(dir);

  {
    Engine e(dir);
    CHECK(e.Put("hello", "world").ok());
    std::string v;
    CHECK(e.Get("hello", &v).ok());
    CHECK_EQ(v, std::string("world"));
    CHECK(e.Get("nonexistent", &v).IsNotFound());
  }

  CleanDir(dir);
}

TEST(Engine_Overwrite) {
  const std::string dir = "./t_engine2";
  CleanDir(dir);

  {
    Engine e(dir);
    CHECK(e.Put("k", "v1").ok());
    CHECK(e.Put("k", "v2").ok());
    std::string v;
    CHECK(e.Get("k", &v).ok());
    CHECK_EQ(v, std::string("v2"));  // 读到最新值
  }

  CleanDir(dir);
}

TEST(Engine_Delete) {
  const std::string dir = "./t_engine3";
  CleanDir(dir);

  {
    Engine e(dir);
    CHECK(e.Put("k", "v").ok());
    CHECK(e.Delete("k").ok());
    std::string v;
    CHECK(e.Get("k", &v).IsNotFound());  // 删除后读不到
  }

  CleanDir(dir);
}

TEST(Engine_FlushPersist) {
  const std::string dir = "./t_engine4";
  CleanDir(dir);

  {
    Engine e(dir);
    for (int i = 0; i < 1000; ++i) {
      CHECK(e.Put("key_" + std::to_string(i),
                  "value_" + std::to_string(i)).ok());
    }
    CHECK(e.Flush().ok());  // 手动刷盘

    // flush 后仍能读到
    std::string v;
    CHECK(e.Get("key_500", &v).ok());
    CHECK_EQ(v, std::string("value_500"));
  }

  CleanDir(dir);
}

TEST(Engine_Recover) {
  const std::string dir = "./t_engine5";
  CleanDir(dir);

  {
    Engine e(dir);
    CHECK(e.Put("persist", "yes").ok());
    CHECK(e.Put("k1", "v1").ok());
    CHECK(e.Put("k2", "v2").ok());
  }  // 析构，模拟「退出」

  {
    // 重新打开，模拟「重启」，数据应从 WAL 恢复
    Engine e2(dir);
    std::string v;
    CHECK(e2.Get("persist", &v).ok());
    CHECK_EQ(v, std::string("yes"));
    CHECK(e2.Get("k1", &v).ok());
    CHECK_EQ(v, std::string("v1"));
    CHECK(e2.Get("k2", &v).ok());
    CHECK_EQ(v, std::string("v2"));
  }

  CleanDir(dir);
}
