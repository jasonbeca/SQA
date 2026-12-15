#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>

namespace sqa {
// MSB-first bounded bit reader. Offsets describe the supplied byte buffer;
// packet unescaping must carry a separate mapping back to original file bytes.
class BitReader {
public:
    explicit BitReader(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}
    std::size_t position() const { return position_; }
    std::size_t remaining() const { return bytes_.size() * 8 - position_; }
    std::uint32_t peek(unsigned count) const {
        if (count > 32) throw std::invalid_argument("bit peek exceeds 32 bits");
        if (count > remaining()) throw std::out_of_range("truncated bitstream");
        std::uint32_t value = 0;
        for (unsigned i = 0; i < count; ++i) {
            const auto pos = position_ + i;
            value = (value << 1) | ((bytes_[pos / 8] >> (7 - pos % 8)) & 1);
        }
        return value;
    }
    std::uint32_t read(unsigned count) {
        if (count > 32) throw std::invalid_argument("bit read exceeds 32 bits");
        if (count > remaining()) throw std::out_of_range("truncated bitstream");
        std::uint32_t value = 0;
        for (unsigned i = 0; i < count; ++i, ++position_)
            value = (value << 1) | ((bytes_[position_ / 8] >> (7 - position_ % 8)) & 1);
        return value;
    }
    std::uint32_t ue() {
        const auto start = position_;
        try {
            unsigned zeros = 0;
            while (read(1) == 0) {
                if (++zeros > 31) throw std::overflow_error("Exp-Golomb value exceeds supported range");
            }
            return ((std::uint32_t{1} << zeros) - 1) + read(zeros);
        } catch (...) { position_ = start; throw; }
    }
    std::int32_t se() {
        const auto start = position_;
        const auto code = ue();
        if (code == UINT32_MAX) { position_ = start; throw std::overflow_error("signed Exp-Golomb exceeds int32"); }
        return (code & 1) ? static_cast<std::int32_t>((std::uint64_t{code} + 1) / 2)
                          : -static_cast<std::int32_t>(code / 2);
    }
private:
    std::span<const std::uint8_t> bytes_;
    std::size_t position_ = 0;
};
}
