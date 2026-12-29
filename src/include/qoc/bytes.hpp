// Wspólne narzędzia QOC do czytania i pisania bajtów.
//
// ZASADA: każda liczba dłuższa niż bajt jest zapisana jako little-endian, czyli od
// najmłodszego bajtu. Liczba 0x1234 to w pliku bajty 34 12. Obowiązuje to zawsze,
// niezależnie od procesora, dlatego liczby zapisujemy i czytamy tylko funkcjami stąd.

#pragma once
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <xmmintrin.h>
#endif

namespace qoc {

using std::size_t;
using Byte = std::uint8_t;
using Bytes = std::vector<Byte>;
using View = std::span<const Byte>;

inline void put(Bytes& out, std::uint64_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) out.push_back(static_cast<Byte>(value >> (8 * i)));
}

inline void append(Bytes& out, View data) { out.insert(out.end(), data.begin(), data.end()); }

template <class T>
T load(const Byte* p) {
    T value;
    std::memcpy(&value, p, sizeof value);
    if constexpr (std::endian::native == std::endian::big) value = std::byteswap(value);
    return value;
}

// Podpowiedź dla procesora: te dane zaraz się przydadzą. Nie zmienia wyniku, tylko czas.
inline void prefetch([[maybe_unused]] const void* p) {
#if defined(__GNUC__) || defined(__clang__)
    __builtin_prefetch(p);
#elif defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    _mm_prefetch(static_cast<const char*>(p), _MM_HINT_T0);
#endif
}

// Suma kontrolna: 4 bajty, które prawie na pewno wyjdą inne, gdy zmieni się choć jeden
// bit danych. Miesza po 8 bajtów naraz, a brakujące na końcu liczy jako zera.
inline std::uint32_t checksum(View data) {
    std::uint64_t h = data.size();
    for (size_t i = 0; i < data.size(); i += 8) {
        std::uint64_t word = 0;
        if (i + 8 <= data.size()) word = load<std::uint64_t>(&data[i]);
        else for (size_t j = i; j < data.size(); ++j) word |= std::uint64_t{data[j]} << (8 * (j - i));
        h = (h ^ word) * 0x9E3779B185EBCA87u;
        h ^= h >> 32;
    }
    return static_cast<std::uint32_t>(h);
}

// Czyta kolejne bajty. Gdy ich zabraknie, daje zera i zapamiętuje `failed`, dzięki
// czemu uszkodzony plik nie wyjdzie poza bufor.
class Reader {
public:
    Reader() = default;
    explicit Reader(View data) : data_(data) {}

    bool failed = false;

    size_t left() const { return data_.size() - pos_; }
    bool finished() const { return !failed && left() == 0; }

    View take(size_t n) {
        if (n > left()) {
            failed = true;
            return {};
        }
        pos_ += n;
        return data_.subspan(pos_ - n, n);
    }
    size_t byte() {
        if (pos_ == data_.size()) {
            failed = true;
            return 0;
        }
        return data_[pos_++];
    }
    std::uint64_t number(int bytes) {
        std::uint64_t value = 0;
        for (int i = 0; i < bytes; ++i) value |= std::uint64_t{byte()} << (8 * i);
        return value;
    }

private:
    View data_;
    size_t pos_ = 0;
};

}  // namespace qoc
