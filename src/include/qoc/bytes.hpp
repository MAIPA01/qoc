// QOC's shared tools for reading and writing bytes.
//
// RULE: every number longer than a byte is stored as little-endian, that is starting with the
// lowest byte. The number 0x1234 is the bytes 34 12 in the file. This always holds, whatever the
// processor, so numbers are only written and read with the functions here.

#pragma once
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <xmmintrin.h>
#endif

namespace qoc {

using std::size_t;
using Byte = std::uint8_t;
// A plain std::vector first fills new space with zeros. We write to it right away, so we skip that.
// Where zeros are needed, ask for them: resize(n, 0).
template <typename T>
struct NoZeros : std::allocator<T> {
    NoZeros() = default;
    template <typename U> NoZeros(const NoZeros<U>&) noexcept {}
    template <typename U> struct rebind { using other = NoZeros<U>; };
    template <typename U> void construct(U* place) { ::new (static_cast<void*>(place)) U; }
    template <typename U, typename... Values> void construct(U* place, Values&&... values) { ::new (static_cast<void*>(place)) U(std::forward<Values>(values)...); }
};
using Bytes = std::vector<Byte, NoZeros<Byte>>;
using View = std::span<const Byte>;

inline void put(Bytes& out, std::uint64_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) out.push_back(static_cast<Byte>(value >> (8 * i)));
}

// A number of any length: 7 bits per byte, starting with the lowest. The highest bit of a byte
// tells that another one follows. Small numbers take only one byte.
inline void putShort(Bytes& out, std::uint64_t value) {
    for (; value >= 128; value >>= 7) out.push_back(static_cast<Byte>(value % 128 + 128));
    out.push_back(static_cast<Byte>(value));
}

inline void append(Bytes& out, View data) { out.insert(out.end(), data.begin(), data.end()); }

template <class T>
T load(const Byte* p) {
    T value;
    std::memcpy(&value, p, sizeof value);
    if constexpr (std::endian::native == std::endian::big) value = std::byteswap(value);
    return value;
}
template <typename T>
void store(Byte* p, T value) {
    if constexpr (std::endian::native == std::endian::big) value = std::byteswap(value);
    std::memcpy(p, &value, sizeof value);
}

// 8 bytes as a number whose first byte is the highest one. This is how successive bits are read.
inline std::uint64_t loadBig(const Byte* p) { return std::byteswap(load<std::uint64_t>(p)); }

// A hint for the processor: this data is needed soon. It does not change the result, only the time.
inline void prefetch([[maybe_unused]] const void* p) {
#if defined(__GNUC__) || defined(__clang__)
    __builtin_prefetch(p);
#elif defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    _mm_prefetch(static_cast<const char*>(p), _MM_HINT_T0);
#endif
}

// Checksum: 4 bytes that almost certainly differ if even one bit of the data changes.
// Mixes 8 bytes at a time and counts missing bytes at the end as zeros.
class Checksum {
public:
    // The data is ready up to the end of `data`. Adds whatever has not been counted yet, 32 bytes at a time.
    void add(View data) {
        // Four sums at once, because a single one would have to wait for the previous multiplication.
        // Word number i (8 bytes, the last one padded with zeros) goes to sum number i % 4.
        auto sums = sums_;
        for (; done_ + 32 <= data.size(); done_ += 32)
            for (size_t k = 0; k < 4; ++k) sums[k] = mix(sums[k], load<std::uint64_t>(&data[done_ + 8 * k]));
        sums_ = sums;
    }
    std::uint32_t finish(View data) {
        add(data);
        for (size_t k = 0; done_ < data.size(); done_ += 8, ++k) {
            std::uint64_t word = 0;
            for (size_t b = 0; b < 8 && done_ + b < data.size(); ++b) word |= std::uint64_t{data[done_ + b]} << (8 * b);
            sums_[k] = mix(sums_[k], word);
        }
        std::uint64_t all = data.size();
        for (const std::uint64_t sum : sums_) all = mix(all, sum);
        return static_cast<std::uint32_t>(all);
    }

private:
    static std::uint64_t mix(std::uint64_t sum, std::uint64_t word) {
        sum = (sum ^ word) * 0x9E3779B185EBCA87u;
        return sum ^ sum >> 32;
    }

    std::array<std::uint64_t, 4> sums_{0, 1, 2, 3};
    size_t done_ = 0;
};
inline std::uint32_t checksum(View data) { return Checksum().finish(data); }

// Reads one byte after another. When there are none left, it gives zeros and remembers `failed`,
// so a damaged file cannot reach outside the buffer.
class Reader {
public:
    Reader() = default;
    explicit Reader(View data) : at_(data.data()), end_(data.data() + data.size()) {}

    bool failed = false;

    View rest() const { return {at_, end_}; }  // everything not read yet
    size_t left() const { return static_cast<size_t>(end_ - at_); }
    bool finished() const { return !failed && left() == 0; }

    View take(size_t n) {
        if (n > left()) {
            failed = true;
            return {};
        }
        at_ += n;
        return {at_ - n, n};
    }
    size_t byte() {
        if (at_ == end_) {
            failed = true;
            return 0;
        }
        return *at_++;
    }
    std::uint64_t number(int bytes) {
        std::uint64_t value = 0;
        for (int i = 0; i < bytes; ++i) value |= std::uint64_t{byte()} << (8 * i);
        return value;
    }

    std::uint64_t shortNumber() {  // see putShort
        std::uint64_t value = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            const std::uint64_t part = byte();
            value |= (part & 127) << shift;
            if (part < 128) return value;
        }
        failed = true;
        return 0;
    }

private:
    const Byte* at_ = nullptr;
    const Byte* end_ = nullptr;
};

}  // namespace qoc
