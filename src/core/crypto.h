// Ciphers of the original game. Spec: docs/formats/all_container.md, docs/formats/text_files.md
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace sarac {

using CipherKey = std::array<uint8_t, 128>;

// FUN_005783e6: cipher type 4 (".ALL" directory). In place.
void decryptType4(uint8_t* buf, size_t len, const CipherKey& key);

// FUN_00578370: whole-file cipher of text-derived '$' files. In place.
void decryptBFile(uint8_t* buf, size_t len, const CipherKey& key);

// B_FILE::GetName string decoding: s[i] ^= (len + i). In place.
void decodeName(uint8_t* s, size_t len);

}  // namespace sarac
