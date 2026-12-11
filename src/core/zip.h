// A zip file of stored (uncompressed) entries: a problem report's files in one, readable by any unzip and by
// tools/report_view.html. Reading back: entries stored this way only (the tests, and a report checked before sending).
#pragma once
#include "types.h"
#include <string>
#include <vector>

namespace fl {

struct ZipEntry {
    std::string name;            // "a/b.txt": forward slashes, no leading slash
    std::string data;
};

std::vector<u8> zip_store(const std::vector<ZipEntry> &entries);
bool zip_read_stored(const std::vector<u8> &zip, std::vector<ZipEntry> &out);

}  // namespace fl