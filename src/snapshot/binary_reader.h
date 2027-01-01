#pragma once
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <string>

namespace autohouse {
class BinaryReader {
public:
    explicit BinaryReader(std::span<const std::uint8_t> data, std::size_t start = 0) : bytes(data), position(start) {}
    template<typename T> T read() {
        if (position > bytes.size() || sizeof(T) > bytes.size() - position) throw std::runtime_error("Truncated binary record");
        T value{};
        std::memcpy(&value, bytes.data() + position, sizeof(T));
        position += sizeof(T);
        return value;
    }
    void skip(std::size_t size) {
        if (position > bytes.size() || size > bytes.size() - position) throw std::runtime_error("Truncated binary block");
        position += size;
    }
    std::string text() {
        const auto length = read<std::uint64_t>();
        if (length > 65536 || length > bytes.size() - position) throw std::runtime_error("Invalid string length");
        std::string value(reinterpret_cast<const char*>(bytes.data() + position), static_cast<std::size_t>(length));
        skip(static_cast<std::size_t>(length));
        for (const unsigned char c : value) if (c < 32 || c > 126) throw std::runtime_error("Non-ASCII game identifier");
        return value;
    }
    std::span<const std::uint8_t> bytes;
    std::size_t position;
};
}
