#pragma once
#include "bit_reader.h"
namespace sqa {
// Arithmetic interval engine from SVAC 5.3.3.2.2 and 5.3.3.3.3.2.
// Context selection/adaptation belongs to a separate layer. Input starts at
// the unescaped patch entropy byte, not at its NAL or patch header.
class ArithmeticDecoder {
public:
    struct State {
        std::uint8_t rT1{255};
        std::uint16_t valueT{};
        unsigned rangeTail{255};
        unsigned valueTail{};
        bool renormalize{true};
    };
    explicit ArithmeticDecoder(std::span<const std::uint8_t> data, unsigned bound=254)
        : bits_(data), bound_(bound) {
        if (!bound || bound > 65534) throw std::invalid_argument("Unsupported arithmetic normalization bound");
        state_.rT1 = 255;
        state_.rangeTail = 255;
        state_.valueT = bits_.read(10);
    }
    const State& state() const { return state_; }
    std::size_t consumedBits() const { return bits_.position(); }

    bool decodeProbability(unsigned lgProbability, bool mostProbable) {
        if (lgProbability < 1 || lgProbability > 256) throw std::invalid_argument("Arithmetic probability outside 1..256");
        const auto saved = *this;
        try {
            return decision(lgProbability, mostProbable);
        } catch (...) {
            *this = saved;
            throw;
        }
    }

    bool bypass() {
        const auto saved = *this;
        try {
            const auto newBit = bits_.read(1);
            auto valueT = (state_.valueT << 1) | (newBit & 1);
            auto valueT_9b = valueT >> 1;
            bool binVal;
            if (valueT_9b >= (256 + state_.rT1)) {
                valueT_9b = valueT_9b - 256 - state_.rT1;
                valueT = (valueT & 1) | (valueT_9b << 1);
                binVal = true;
            } else {
                binVal = false;
            }
            state_.valueT = valueT & 0x3FF;
            return binVal;
        } catch (...) {
            *this = saved;
            throw;
        }
    }

    bool stuffing() {
        const auto saved = *this;
        try {
            const bool s_flag = (state_.rT1 == 0);
            state_.rT1 = state_.rT1 - 1;
            auto valueT = state_.valueT;
            if (s_flag) {
                const auto newBit = bits_.read(1);
                valueT = (valueT << 1) | (newBit & 1);
            }
            auto valueT_9b = valueT >> 1;
            bool binVal;
            if (valueT_9b >= (256 + state_.rT1)) {
                valueT_9b = valueT_9b - 256 - state_.rT1;
                valueT = (valueT & 1) | (valueT_9b << 1);
                const unsigned shift_num = (((bits_.position() + 7) & 0x7) == 0) ? 7 : 8;
                bits_.read(shift_num);
                while (bits_.position() % 8 != 0) {
                    bits_.read(1);
                }
                state_.rT1 = 0;
                binVal = true;
            } else {
                binVal = false;
            }
            state_.valueT = valueT & 0x3FF;
            state_.rangeTail = state_.rT1;
            return binVal;
        } catch (...) {
            *this = saved;
            throw;
        }
    }

    std::uint32_t readRawBits(unsigned count) {
        return bits_.read(count);
    }

    void reinit() {
        while (bits_.position() % 8 != 0) {
            bits_.read(1);
        }
        state_.rT1 = 255;
        state_.rangeTail = 255;
        state_.valueT = bits_.read(10);
    }

private:
    BitReader bits_;
    unsigned bound_;
    State state_;

    static std::uint8_t renorm(std::uint32_t t_rlps) {
        for (int i = 8; i >= 0; --i) {
            if ((t_rlps >> i) & 1) return 8 - i;
        }
        return 8;
    }

    bool decision(unsigned lg_pmps, bool predMps) {
        const bool s_flag = (state_.rT1 < lg_pmps);
        std::uint32_t t_rlps = s_flag ? (lg_pmps + state_.rT1) : lg_pmps;
        state_.rT1 = (std::uint8_t)(state_.rT1 - lg_pmps);
        auto valueT = state_.valueT;
        if (s_flag) {
            const auto newBit = bits_.read(1);
            valueT = (valueT << 1) | (newBit & 1);
        }
        auto valueT_9b = valueT >> 1;
        bool binVal;
        if (valueT_9b >= (256 + state_.rT1)) {
            valueT_9b = valueT_9b - 256 - state_.rT1;
            valueT = (valueT & 1) | (valueT_9b << 1);
            const auto shift_num = renorm(t_rlps);
            if (shift_num) {
                const auto newBits = bits_.read(shift_num);
                valueT = (valueT << shift_num) | newBits;
            }
            t_rlps = t_rlps << shift_num;
            state_.rT1 = t_rlps & 0xFF;
            binVal = !predMps;
        } else {
            binVal = predMps;
        }
        state_.valueT = valueT & 0x3FF;
        state_.rangeTail = state_.rT1;
        return binVal;
    }
};
}
