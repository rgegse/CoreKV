// ============================================================================
// Compaction 单元测试
//
// 验收标准：
//   1. Merge 能把多个有序 SSTable 归并成一个有序文件，且同 key 去重
//      （保留层级更小的版本）
//   2. Merge 结果 key 严格有序，且每个 key 只剩最新版本
//   3. MaybeScheduleCompact 在 L0 文件数达标时触发合并、更新 manifest
//   4. L0 文件数不足时不做任何事
// ============================================================================

#include <cstdio>
#include <string>
#include <vector>

#include "corekv/compaction.h"
#include "corekv/manifest.h"
#include "corekv/sstable.h"
#include "test_framework.h"

using corekv::Compaction;
using corekv::FileMetaData;
using corekv::Manifest;
using corekv::SSTable;

namespace {

// 构造一个有序的 SSTable 文件，返回路径
std::string BuildTable(const std::string& path,
                       const std::vector<SSTable::KV>& kvs) {
  std::remove(path.c_str());
  SSTable::Build(path, kvs);
  return path;
}

}  // namespace

TEST(Compaction_MergeBasic) {
  // 两个有序表，key 交错，无重复 key
  // 表 A：a, c, e
  // 表 B：b, d, f
  // 期望合并后：a, b, c, d, e, f
  std::string fa = "t_merge_a.sst";
  std::string fb = "t_merge_b.sst";
  std::string fo = "t_merge_out.sst";

  BuildTable(fa, {{"a", "va"}, {"c", "vc"}, {"e", "ve"}});
  BuildTable(fb, {{"b", "vb"}, {"d", "vd"}, {"f", "vf"}});

  std::vector<std::string> inputs = {fa, fb};
  std::vector<int> levels = {0, 0};
  CHECK(Compaction::Merge(inputs, levels, fo).ok());

  auto out = SSTable::Open(fo);
  CHECK(out != nullptr);

  SSTable::Iterator it(out.get());
  std::vector<std::string> keys;
  while (it.Valid()) {
    keys.push_back(it.key().ToString());
    it.Next();
  }
  CHECK_EQ(keys.size(), 6u);
  CHECK_EQ(keys[0], std::string("a"));
  CHECK_EQ(keys[5], std::string("f"));

  std::remove(fa.c_str());
  std::remove(fb.c_str());
  std::remove(fo.c_str());
}

TEST(Compaction_MergeDedup) {
  // 两个表有重复 key，L0 比 L1 新，同 key 保留 level 更小的
  // 表 A(level 0)：k1=old_A, k2=A
  // 表 B(level 1)：k1=new_B, k3=B
  // k1 冲突，level 0 < 1，应保留 A 的 "old_A"
  std::string fa = "t_merge_da.sst";
  std::string fb = "t_merge_db.sst";
  std::string fo = "t_merge_dout.sst";

  BuildTable(fa, {{"k1", "old_A"}, {"k2", "A"}});
  BuildTable(fb, {{"k1", "new_B"}, {"k3", "B"}});

  std::vector<std::string> inputs = {fa, fb};
  std::vector<int> levels = {0, 1};  // fa 更新
  CHECK(Compaction::Merge(inputs, levels, fo).ok());

  auto out = SSTable::Open(fo);
  CHECK(out != nullptr);
  std::string v;
  CHECK(out->Get("k1", &v));
  CHECK_EQ(v, std::string("old_A"));  // level 0 的版本胜出
  CHECK(out->Get("k2", &v));
  CHECK_EQ(v, std::string("A"));
  CHECK(out->Get("k3", &v));
  CHECK_EQ(v, std::string("B"));

  // 去重后应只有 3 条
  SSTable::Iterator it(out.get());
  int count = 0;
  while (it.Valid()) {
    ++count;
    it.Next();
  }
  CHECK_EQ(count, 3);

  std::remove(fa.c_str());
  std::remove(fb.c_str());
  std::remove(fo.c_str());
}

TEST(Compaction_MergeEmpty) {
  // 空输入应返回 InvalidArgument
  std::vector<std::string> inputs;
  std::vector<int> levels;
  CHECK(!Compaction::Merge(inputs, levels, "t_merge_empty.sst").ok());
}

TEST(Compaction_Schedule) {
  // L0 文件数达到阈值（4）时触发合并
  std::string mf = "t_compact_manifest.log";
  std::remove(mf.c_str());

  // 目录用当前目录，文件直接放这里
  const std::string dir = ".";

  // 建 4 个 L0 文件（达到触发阈值），key 互不重叠
  std::vector<std::string> l0_files;
  std::vector<std::string> all_keys;
  for (int i = 0; i < 4; ++i) {
    std::string fn = "./" + std::to_string(i + 1) + ".sst";
    BuildTable(fn, {{"k" + std::to_string(i * 10), "v"},
                    {"k" + std::to_string(i * 10 + 1), "v"}});
    l0_files.push_back(fn);
  }

  {
    Manifest m(mf);
    for (int i = 0; i < 4; ++i) {
      FileMetaData meta;
      meta.level = 0;
      meta.file_number = i + 1;
      meta.smallest = "k" + std::to_string(i * 10);
      meta.largest = "k" + std::to_string(i * 10 + 1);
      m.AddFile(meta);
    }
    CHECK_EQ(m.files().size(), 4u);

    // 触发合并
    CHECK(Compaction::MaybeScheduleCompact(&m, dir).ok());

    // 合并后：4 个 L0 没了，剩 1 个 L1 文件
    CHECK_EQ(m.files().size(), 1u);
    CHECK_EQ(m.files()[0].level, 1);
  }

  // 清理测试产生的 .sst 文件
  for (int i = 1; i <= 5; ++i) {
    std::string fn = "./" + std::to_string(i) + ".sst";
    std::remove(fn.c_str());
  }
  std::remove(mf.c_str());
}

TEST(Compaction_ScheduleBelowThreshold) {
  // L0 文件数不足阈值时，不做任何事
  std::string mf = "t_compact_manifest2.log";
  std::remove(mf.c_str());

  {
    Manifest m(mf);
    FileMetaData meta;
    meta.level = 0;
    meta.file_number = 1;
    meta.smallest = "a";
    meta.largest = "z";
    m.AddFile(meta);

    CHECK(Compaction::MaybeScheduleCompact(&m, ".").ok());
    // 没有触发合并，文件列表不变
    CHECK_EQ(m.files().size(), 1u);
    CHECK_EQ(m.files()[0].level, 0);
  }

  std::remove(mf.c_str());
}
