// ============================================================================
// Manifest 单元测试
//
// 验收标准：
//   1. AddFile / RemoveFile 后，files() 反映正确的文件列表
//   2. 重新打开同一 manifest 文件（构造时 Recover），能精确还原结构
//   3. next_file_number 正确递增
// ============================================================================

#include <cstdio>
#include <string>

#include "corekv/manifest.h"
#include "test_framework.h"

using corekv::FileMetaData;
using corekv::Manifest;

static const char* kTestManifest = "test_manifest.log";

TEST(Manifest_AddAndRecover) {
  // 先删掉旧文件，保证从干净状态开始
  std::remove(kTestManifest);

  {
    Manifest m(kTestManifest);
    FileMetaData f1;
    f1.level = 0;
    f1.file_number = 1;
    f1.smallest = "a";
    f1.largest = "m";
    m.AddFile(f1);

    FileMetaData f2;
    f2.level = 1;
    f2.file_number = 2;
    f2.smallest = "n";
    f2.largest = "z";
    m.AddFile(f2);

    CHECK_EQ(m.files().size(), 2u);
    CHECK_EQ(m.next_file_number(), 3u);
  }  // 析构关闭文件

  // 重新打开，恢复
  {
    Manifest m2(kTestManifest);
    CHECK_EQ(m2.files().size(), 2u);
    CHECK_EQ(m2.files()[0].level, 0);
    CHECK_EQ(m2.files()[0].file_number, 1u);
    CHECK_EQ(m2.files()[0].smallest, std::string("a"));
    CHECK_EQ(m2.files()[1].level, 1);
    CHECK_EQ(m2.files()[1].file_number, 2u);
    CHECK_EQ(m2.files()[1].largest, std::string("z"));
    CHECK_EQ(m2.next_file_number(), 3u);
  }

  std::remove(kTestManifest);
}

TEST(Manifest_RemoveFile) {
  std::remove(kTestManifest);

  {
    Manifest m(kTestManifest);
    FileMetaData f1;
    f1.level = 0;
    f1.file_number = 1;
    f1.smallest = "a";
    f1.largest = "m";
    m.AddFile(f1);

    FileMetaData f2;
    f2.level = 0;
    f2.file_number = 2;
    f2.smallest = "n";
    f2.largest = "z";
    m.AddFile(f2);

    m.RemoveFile(1);  // 删掉 file_number=1 的

    CHECK_EQ(m.files().size(), 1u);
    CHECK_EQ(m.files()[0].file_number, 2u);
  }

  // 恢复后应该只剩 file_number=2 的一个
  {
    Manifest m2(kTestManifest);
    CHECK_EQ(m2.files().size(), 1u);
    CHECK_EQ(m2.files()[0].file_number, 2u);
    CHECK_EQ(m2.next_file_number(), 3u);
  }

  std::remove(kTestManifest);
}

TEST(Manifest_ChineseKey) {
  std::remove(kTestManifest);

  {
    Manifest m(kTestManifest);
    FileMetaData f;
    f.level = 0;
    f.file_number = 1;
    f.smallest = "苹果";
    f.largest = "香蕉";
    m.AddFile(f);
  }

  {
    Manifest m2(kTestManifest);
    CHECK_EQ(m2.files().size(), 1u);
    CHECK_EQ(m2.files()[0].smallest, std::string("苹果"));
    CHECK_EQ(m2.files()[0].largest, std::string("香蕉"));
  }

  std::remove(kTestManifest);
}

TEST(Manifest_EmptyFile) {
  // 空 manifest 文件（不存在则新建），恢复后应为空
  std::remove(kTestManifest);

  Manifest m(kTestManifest);
  CHECK_EQ(m.files().size(), 0u);
  CHECK_EQ(m.next_file_number(), 1u);

  std::remove(kTestManifest);
}
