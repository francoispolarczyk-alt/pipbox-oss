#pragma once
#include "Arduino.h"
#include <map>
#include <vector>
#include <algorithm>
#define FILE_READ "r"
inline std::map<std::string,std::vector<uint8_t>> fakeFiles;
class File {
 public:
  File() = default;
  explicit File(const String &p) : path_(p), open_(p=="/" || fakeFiles.count(p)) {
    if (p=="/") for (const auto &item:fakeFiles) entries_.push_back(item.first);
  }
  explicit operator bool() const { return open_; }
  bool isDirectory() const { return path_=="/"; }
  const char *name() const { return path_.c_str(); }
  void close() { open_=false; }
  uint32_t size() const { return uint32_t(fakeFiles.at(path_).size()); }
  size_t read(uint8_t *dst,size_t count) {
    auto &bytes=fakeFiles.at(path_); count=std::min(count,bytes.size());
    memcpy(dst,bytes.data(),count); return count;
  }
  File openNextFile() { return index_<entries_.size() ? File(entries_[index_++]) : File(); }
 private:
  String path_; bool open_=false; std::vector<String> entries_; size_t index_=0;
};
struct FakeSd {
  bool failRename=false;
  File open(const String &path,const char * = FILE_READ) { return File(path); }
  bool exists(const String &path) { return fakeFiles.count(path); }
  bool rename(const String &from,const String &to) {
    if (failRename || !exists(from) || exists(to)) return false;
    fakeFiles[to]=fakeFiles.at(from); fakeFiles.erase(from); return true;
  }
};
inline FakeSd SD;
