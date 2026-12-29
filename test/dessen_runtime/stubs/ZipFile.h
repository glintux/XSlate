#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

class Print;

class ZipFile {
 public:
  explicit ZipFile(const std::string&) {}
  bool open() { return false; }
  void close() {}
  uint8_t* readFileToMemory(const char*, size_t* sizeOut = nullptr, bool = false) {
    if (sizeOut) *sizeOut = 0;
    return nullptr;
  }
  bool readFileToStream(const char*, Print&, size_t = 4096) { return false; }
};
