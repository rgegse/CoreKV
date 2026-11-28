// ============================================================================
// SkipList 单元测试
// ============================================================================

#include <string>

#include "corekv/arena.h"
#include "corekv/skiplist.h"
#include "test_framework.h"

using corekv::Arena;
using corekv::SkipList;

TEST(SkipList_InsertAndContains) {
  Arena arena;
  SkipList list(&arena);

  CHECK(!list.Contains("apple"));

  list.Insert("apple");
  list.Insert("banana");
  list.Insert("cherry");

  CHECK(list.Contains("apple"));
  CHECK(list.Contains("banana"));
  CHECK(list.Contains("cherry"));
  CHECK(!list.Contains("durian"));
}

TEST(SkipList_InsertDuplicate) {
  Arena arena;
  SkipList list(&arena);
  list.Insert("key");
  list.Insert("key");  // 重复插入不报错
  CHECK(list.Contains("key"));
}

TEST(SkipList_IteratorOrder) {
  Arena arena;
  SkipList list(&arena);
  // 乱序插入，验证迭代器按字典序输出
  list.Insert("pear");
  list.Insert("apple");
  list.Insert("orange");
  list.Insert("banana");

  SkipList::Iterator it(&list);
  it.SeekToFirst();
  CHECK(it.Valid());
  CHECK_EQ(it.key().ToString(), std::string("apple"));
  it.Next();
  CHECK_EQ(it.key().ToString(), std::string("banana"));
  it.Next();
  CHECK_EQ(it.key().ToString(), std::string("orange"));
  it.Next();
  CHECK_EQ(it.key().ToString(), std::string("pear"));
  it.Next();
  CHECK(!it.Valid());  // 遍历结束
}

TEST(SkipList_IteratorSeek) {
  Arena arena;
  SkipList list(&arena);
  list.Insert("apple");
  list.Insert("banana");
  list.Insert("cherry");

  SkipList::Iterator it(&list);
  it.Seek("banana");  // 定位到 >= "banana"
  CHECK(it.Valid());
  CHECK_EQ(it.key().ToString(), std::string("banana"));

  it.Seek("blueberry");  // 定位到第一个 >= "blueberry"，即 "cherry"
  CHECK(it.Valid());
  CHECK_EQ(it.key().ToString(), std::string("cherry"));

  it.Seek("zzz");  // 超出范围
  CHECK(!it.Valid());
}

TEST(SkipList_LargeScale) {
  Arena arena;
  SkipList list(&arena);
  const int N = 10000;
  for (int i = 0; i < N; ++i) {
    list.Insert(std::string("key_") + std::to_string(i));
  }
  // 抽查几个
  CHECK(list.Contains("key_0"));
  CHECK(list.Contains("key_9999"));
  CHECK(list.Contains("key_5000"));
  CHECK(!list.Contains("key_10000"));

  // 验证有序遍历数量正确
  SkipList::Iterator it(&list);
  it.SeekToFirst();
  int count = 0;
  while (it.Valid()) {
    ++count;
    it.Next();
  }
  CHECK_EQ(count, N);
}
