// Bytes packed for the way (operation saves of 20 MB, ground files, reports) with Windows' own compressor (cabinet.dll,
// Windows 8 and later; the MSZIP method: a second or less for a save). Where it is missing, files travel as they are.
#pragma once
#include "types.h"
#include <vector>

namespace fl {

bool pack_available();
// false: not available, or not worth it (less than a tenth saved)
bool pack_bytes(const std::vector<u8> &data, std::vector<u8> &packed);
// size: what must come out, exactly; anything else is refused
bool unpack_bytes(const std::vector<u8> &packed, size_t size, std::vector<u8> &data);

}  // namespace fl
