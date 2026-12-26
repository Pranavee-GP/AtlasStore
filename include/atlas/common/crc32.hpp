#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace atlas {

uint32_t crc32(const uint8_t* data, size_t len, uint32_t seed = 0) noexcept;

inline uint32_t crc32(std::string_view sv, uint32_t seed = 0) noexcept {
    return crc32(reinterpret_cast<const uint8_t*>(sv.data()), sv.size(), seed);
}

}  // namespace atlas
