// Wspólne narzędzia QOC do czytania i pisania bajtów.
//
// ZASADA: każda liczba dłuższa niż bajt jest zapisana jako little-endian, czyli od
// najmłodszego bajtu. Liczba 0x1234 to w pliku bajty 34 12. Obowiązuje to zawsze,
// niezależnie od procesora, dlatego liczby zapisujemy i czytamy tylko funkcjami stąd.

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
// Zwykły std::vector najpierw wypełnia nowe miejsce zerami. My i tak zaraz je zapisujemy, więc to pomijamy.
// Gdy zera są potrzebne, trzeba o nie poprosić: resize(n, 0).
template <typename T>
struct NoZeros : std::allocator<T> {
    template <typename U> struct rebind { using other = NoZeros<U>; };
    template <typename U> void construct(U* place) { ::new (static_cast<void*>(place)) U; }
    template <typename U, typename... Values> void construct(U* place, Values&&... values) { ::new (static_cast<void*>(place)) U(std::forward<Values>(values)...); }
};
using Bytes = std::vector<Byte, NoZeros<Byte>>;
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
template <typename T>
void store(Byte* p, T value) {
    if constexpr (std::endian::native == std::endian::big) value = std::byteswap(value);
    std::memcpy(p, &value, sizeof value);
}

// 8 bajtów jako liczba, w której pierwszy bajt jest najstarszy. Tak czyta się kolejne bity.
inline std::uint64_t loadBig(const Byte* p) { return std::byteswap(load<std::uint64_t>(p)); }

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
class Checksum {
public:
    // Dane są gotowe aż do końca `data`. Dolicza to, czego jeszcze nie było, po 32 bajty.
    void add(View data) {
        // Cztery sumy naraz, bo jedna musiałaby czekać na wynik poprzedniego mnożenia.
        // Słowo numer i (8 bajtów, ostatnie dopełnione zerami) trafia do sumy numer i % 4.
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

// Czyta kolejne bajty. Gdy ich zabraknie, daje zera i zapamiętuje `failed`, dzięki
// czemu uszkodzony plik nie wyjdzie poza bufor.
class Reader {
public:
    Reader() = default;
    explicit Reader(View data) : at_(data.data()), end_(data.data() + data.size()) {}

    bool failed = false;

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

private:
    const Byte* at_ = nullptr;
    const Byte* end_ = nullptr;
};

}  // namespace qoc
