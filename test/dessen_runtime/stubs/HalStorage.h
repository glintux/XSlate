#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>

class HalFile {
 public:
  std::string data;
  size_t pos = 0;
  bool valid = false;
  bool dir = false;

  explicit operator bool() const { return valid; }
  bool isDirectory() const { return dir; }
  size_t size() const { return data.size(); }
  size_t getName(char* name, size_t len) const {
    if (!name || len == 0) return 0;
    name[0] = '\0';
    return 0;
  }
  size_t read(uint8_t* dst, size_t count) {
    if (!valid || pos >= data.size()) return 0;
    const size_t avail = data.size() - pos;
    const size_t take = count < avail ? count : avail;
    for (size_t i = 0; i < take; ++i) dst[i] = static_cast<uint8_t>(data[pos + i]);
    pos += take;
    return take;
  }
  size_t write(const uint8_t* src, size_t count) {
    data.append(reinterpret_cast<const char*>(src), count);
    return count;
  }
  void close() { valid = false; }
  HalFile openNextFile() { return HalFile{}; }
};

class HalStorageStub {
 public:
  std::map<std::string, std::string> files;

  void reset() { files.clear(); }

  bool exists(const char* path) const { return path && files.find(path) != files.end(); }
  bool mkdir(const char*, bool = false) { return true; }
  bool rmdir(const char*) { return true; }
  bool remove(const char* path) { return path && files.erase(path) > 0; }
  HalFile open(const char*) { return HalFile{}; }

  bool openFileForRead(const char*, const char* path, HalFile& out) {
    const auto it = files.find(path ? path : "");
    if (it == files.end()) return false;
    out.data = it->second;
    out.pos = 0;
    out.valid = true;
    out.dir = false;
    return true;
  }

  bool openFileForWrite(const char*, const char*, HalFile& out) {
    out.data.clear();
    out.pos = 0;
    out.valid = true;
    out.dir = false;
    return true;
  }
};

inline HalStorageStub Storage;
