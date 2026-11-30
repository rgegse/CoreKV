#include "corekv/compaction.h"

#include <algorithm>
#include <cstdio>

namespace corekv {

// ---------------------------------------------------------------------------
// 多路归并
// ---------------------------------------------------------------------------
Status Compaction::Merge(const std::vector<std::string>& inputs,
                         const std::vector<int>& input_levels,
                         const std::string& output_filename) {
  if(inputs.empty())
  {
    return Status::InvalidArgument("Compaction::Merge: inputs 为空");
  }
  if(inputs.size() != input_levels.size())
  {
    return Status::InvalidArgument("Compaction::Merge: 数量不一致");
  }

  std::vector<std::shared_ptr<SSTable>>all_context;
  std::vector<SSTable::Iterator>Iterators;
  std::vector<SSTable::KV>KVs;
  std::string last_key;
  int last_level = 0;
  uint64_t last_seq = 0;
  bool has_last = false;

  for(const std::string& u:inputs)
  {
    std::shared_ptr<SSTable> cur = SSTable::Open(u);
    if(cur == nullptr)
    {
      return Status::IOError("Compaction::Merge: 无法打开输入文件 " );
    }
    Iterators.emplace_back(cur.get());
    all_context.push_back(cur);
  }
  while(true)
  {
    auto it = std::min_element(
    Iterators.begin(), Iterators.end(),
    [](const SSTable::Iterator& a, const SSTable::Iterator& b) {
      if (!a.Valid()) return false;       // 无效的排后面
      if (!b.Valid()) return true;        // 有效的排前面
      return a.key().compare(b.key()) < 0;
    });

    if (it == Iterators.end() || !it->Valid()) break;   // 全无效了

    size_t min_idx = it - Iterators.begin();             // 迭代器转下标
    std::string key = Iterators[min_idx].key().ToString();      // Slice → string
    std::string value = Iterators[min_idx].value().ToString();  // Slice → string
    int level = input_levels[min_idx];
    uint64_t seq = Iterators[min_idx].seq();
    bool is_del = Iterators[min_idx].is_delete();

    SSTable::KV cur_kv;cur_kv.key = key;cur_kv.value = value;
    cur_kv.seq = seq;cur_kv.is_delete = is_del;

    // 去重：相同 key 在归并后连续出现，保留 seq 最大的那个（seq 越大越新）
    if(!has_last || key != last_key)
    {
      KVs.push_back(cur_kv);
      last_key = key;
      last_level = level;
      last_seq = seq;
      has_last = true;
    }
    else if(seq > last_seq)
    {
      KVs.back() = cur_kv;   // 当前更新，覆盖上一条
      last_level = level;
      last_seq = seq;
    }

    Iterators[min_idx].Next();
  }
  return SSTable::Build(output_filename, KVs);
}

// ---------------------------------------------------------------------------
// 触发并执行一次 L0 → L1 合并
// ---------------------------------------------------------------------------
Status Compaction::MaybeScheduleCompact(Manifest* manifest,
                                        const std::string& dir) {
  int level_num = 0;
  std::string l0_smallest;
  std::string l0_largest;
  for(size_t i = 0;i < manifest->files().size();i++)
  {
    if(manifest->files()[i].level == 0)
    {
      level_num++;
      if(level_num == 1)
      {
        l0_smallest = manifest->files()[i].smallest;
        l0_largest  = manifest->files()[i].largest;
      }
      else
      {
        if(manifest->files()[i].largest > l0_largest)
        {
          l0_largest = manifest->files()[i].largest;
        }
        if(manifest->files()[i].smallest < l0_smallest)
        {
          l0_smallest = manifest->files()[i].smallest;
        }
      }
    }
  }
  if(level_num < kL0Trigger)
  {
    return Status::OK();
  }
  else
  {
    std::vector<FileMetaData> to_merge;
    std::vector<std::string>inputs;
    std::vector<int>input_levels;
    for (const auto& f : manifest->files()) {
      if (f.level == 0) {
        to_merge.push_back(f);              // L0 全收
      } else if (f.level == 1) {
        // L1 里与 L0 范围重叠的才收
        bool overlap = (f.largest >= l0_smallest) && (l0_largest >= f.smallest);
        if (overlap) {
          to_merge.push_back(f);
        }
      }  
    }
    uint64_t new_number = manifest->next_file_number();
    std::string new_dir = dir + "/" + std::to_string(new_number) + ".sst";

    // 计算合并后新文件的真实范围：L0 与重叠 L1 文件的并集（不能只看 L0）
    std::string new_smallest = l0_smallest;
    std::string new_largest  = l0_largest;
    for(const auto& fmd : to_merge)
    {
      if (fmd.smallest < new_smallest) new_smallest = fmd.smallest;
      if (fmd.largest  > new_largest)  new_largest  = fmd.largest;
    }

    for(const auto& fmd:to_merge)
    {
      inputs.push_back(dir + "/" + std::to_string(fmd.file_number) + ".sst");
      input_levels.push_back(fmd.level);
    }

    // 崩溃一致性：新文件必须先登记进 Manifest（并落盘），成功后才删旧文件。
    // 这样即使在「删旧文件」的半路崩溃，重启后 Recover 已能看到新文件，
    // 旧文件顶多变成多余残留（下次 compaction 再清），数据不会丢失。
    Status merge_s = Merge(inputs, input_levels, new_dir);
    if(!merge_s.ok())
    {
      return merge_s;   // Merge 失败要如实上报，不能静默吞掉
    }

    FileMetaData new_FileMetaData;
    new_FileMetaData.file_number = new_number;
    new_FileMetaData.level = 1;
    new_FileMetaData.smallest = new_smallest;
    new_FileMetaData.largest  = new_largest;

    // 1. 先登记新文件（AddFile 内部先写盘再更新内存）
    Status add_s = manifest->AddFile(new_FileMetaData);
    if(!add_s.ok())
    {
      // 登记失败：新文件虽已产出，但未纳入 manifest，重启后不会引用到它，
      // 旧文件也都还在，等于这次 compaction 整体回退，数据安全。
      return add_s;
    }

    // 2. 再删除旧文件（此时新文件已持久化进 manifest，删除是安全的）
    for(const FileMetaData& old_dir:to_merge)
    {
      manifest->RemoveFile(old_dir.file_number);
      std::string old_path = dir + "/" + std::to_string(old_dir.file_number) + ".sst";
      std::remove(old_path.c_str());
    }
  }
  return Status::OK();
}

}  // namespace corekv
