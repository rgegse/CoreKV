// ============================================================================
// CoreKV 性能基准测试（Benchmark）
//
// 测什么：
//   1. 顺序写：key 从小到大依次写，测 LSM 追加写的吞吐
//   2. 随机写：key 打乱写，更接近真实负载
//   3. 随机读：写完后随机读，测查找性能（MemTable + SSTable）
//   4. 覆盖写：反复写同一批 key，测覆盖 + Compaction
//
// 用法：
//   bench <数据目录> <条数>
//   例：bench ./bench_data 100000
//
// 输出：每项操作的耗时（ms）和吞吐（ops/s）
// ============================================================================

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

#include "corekv/engine.h"

using corekv::Engine;
using Clock = std::chrono::steady_clock;

namespace {

// 计时工具：返回毫秒
double ElapsedMs(Clock::time_point start, Clock::time_point end) {
  return std::chrono::duration<double, std::milli>(end - start).count();
}

// 清空数据目录（简单粗暴：删掉已知产物文件）
void CleanDir(const std::string& dir) {
  std::remove((dir + "/wal.log").c_str());
  std::remove((dir + "/manifest.log").c_str());
  for (int i = 1; i <= 4096; ++i) {
    std::string fn = dir + "/" + std::to_string(i) + ".sst";
    std::remove(fn.c_str());
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::printf("用法: %s <数据目录> <条数>\n", argv[0]);
    return 1;
  }
  std::string dir = argv[1];
  long long n = std::atoll(argv[2]);
  if (n <= 0) n = 100000;

  std::printf("=== CoreKV Benchmark ===\n");
  std::printf("数据目录: %s\n", dir.c_str());
  std::printf("条目数:   %lld\n\n", n);

  // 生成 key（固定格式，保证可排序）
  auto make_key = [](long long i) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "key_%020lld", i);  // 定长，字典序=数字序
    return std::string(buf);
  };
  auto make_value = [](long long i) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "value_%020lld_abcdefghijklmnopqrstuvwxyz", i);
    return std::string(buf);
  };

  // ---------- 1. 顺序写 ----------
  {
    CleanDir(dir);
    Engine e(dir);
    auto start = Clock::now();
    for (long long i = 0; i < n; ++i) {
      e.Put(make_key(i), make_value(i));
    }
    e.Flush();  // 强制把攒批的数据落盘，计入写成本（真实吞吐）
    auto end = Clock::now();
    double ms = ElapsedMs(start, end);
    std::printf("[顺序写] %lld 条，耗时 %.1f ms，吞吐 %.0f ops/s\n", n, ms,
                n / (ms / 1000.0));
  }

  // ---------- 2. 随机写 ----------
  {
    CleanDir(dir);
    Engine e(dir);
    std::vector<long long> order(n);
    for (long long i = 0; i < n; ++i) order[i] = i;
    std::shuffle(order.begin(), order.end(), std::mt19937(42));

    auto start = Clock::now();
    for (long long i : order) {
      e.Put(make_key(i), make_value(i));
    }
    e.Flush();  // 强制落盘
    auto end = Clock::now();
    double ms = ElapsedMs(start, end);
    std::printf("[随机写] %lld 条，耗时 %.1f ms，吞吐 %.0f ops/s\n", n, ms,
                n / (ms / 1000.0));
  }

  // ---------- 3. 随机读（先顺序写满，再随机读） ----------
  {
    CleanDir(dir);
    Engine e(dir);
    for (long long i = 0; i < n; ++i) {
      e.Put(make_key(i), make_value(i));
    }
    e.Flush();  // 先落盘，保证下面的随机读走 SSTable 路径

    std::vector<long long> order(n);
    for (long long i = 0; i < n; ++i) order[i] = i;
    std::shuffle(order.begin(), order.end(), std::mt19937(42));

    auto start = Clock::now();
    std::string v;
    long long hit = 0;
    for (long long i : order) {
      if (e.Get(make_key(i), &v).ok()) ++hit;
    }
    auto end = Clock::now();
    double ms = ElapsedMs(start, end);
    std::printf("[随机读] %lld 条（命中 %lld），耗时 %.1f ms，吞吐 %.0f ops/s\n",
                n, hit, ms, n / (ms / 1000.0));
  }

  // ---------- 4. 覆盖写（同一批 key 反复写，触发 Compaction） ----------
  {
    CleanDir(dir);
    Engine e(dir);
    const long long rounds = 3;
    auto start = Clock::now();
    for (long long r = 0; r < rounds; ++r) {
      for (long long i = 0; i < n; ++i) {
        e.Put(make_key(i), make_value(i + r * n));  // value 每次不同
      }
    }
    e.Flush();  // 强制落盘
    auto end = Clock::now();
    long long total = rounds * n;
    double ms = ElapsedMs(start, end);
    std::printf("[覆盖写] %lld 条 x %lld 轮，耗时 %.1f ms，吞吐 %.0f ops/s\n", n,
                rounds, ms, total / (ms / 1000.0));
  }

  std::printf("\n=== 完成 ===\n");
  return 0;
}
