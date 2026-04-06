#pragma once

#include <HalStorage.h>

#include <cstring>
#include <functional>
#include <string>

enum class ReadingStatus : uint8_t { None, InProgress, Finished };

// Given a full book path, check its cache to determine reading status.
// Only works for epub files (others always return None).
inline ReadingStatus getReadingStatus(const std::string& bookPath) {
  // Build cache path: /.crosspoint/epub_<hash>
  const auto hash = std::hash<std::string>{}(bookPath);
  char cachePath[64];
  snprintf(cachePath, sizeof(cachePath), "/.crosspoint/epub_%zu", hash);

  // Read progress.bin (6 bytes: spineIndex u16, page u16, pageCount u16)
  char progressPath[96];
  snprintf(progressPath, sizeof(progressPath), "%s/progress.bin", cachePath);

  FsFile f;
  if (!Storage.openFileForRead("RST", progressPath, f)) {
    return ReadingStatus::None;
  }
  uint8_t progData[6];
  int progSize = f.read(progData, 6);
  f.close();
  if (progSize < 4) {
    return ReadingStatus::None;
  }
  uint16_t spineIndex = progData[0] | (progData[1] << 8);

  // Read book.bin to get spineCount
  // Layout: version(1) + lutOffset(4) + spineCount(2)
  char bookPath2[96];
  snprintf(bookPath2, sizeof(bookPath2), "%s/book.bin", cachePath);
  if (!Storage.openFileForRead("RST", bookPath2, f)) {
    // Has progress but can't read metadata — treat as in progress
    return ReadingStatus::InProgress;
  }
  uint8_t bookHeader[7];
  int headerSize = f.read(bookHeader, 7);
  f.close();
  if (headerSize < 7) {
    return ReadingStatus::InProgress;
  }
  uint16_t spineCount = bookHeader[5] | (bookHeader[6] << 8);

  if (spineCount == 0) {
    return ReadingStatus::None;
  }

  // At the last spine item = finished
  if (spineIndex >= spineCount - 1) {
    return ReadingStatus::Finished;
  }

  return ReadingStatus::InProgress;
}
