// rANS - skracanie bajtów
//
// POMYSŁ
//   Zwykły bajt zawsze zajmuje 8 bitów. Jeśli jednak jakiś bajt występuje co drugi raz,
//   wystarczyłby na niego 1 bit, a na bajt występujący raz na 1024 potrzeba 10 bitów.
//   Ogólnie: bajt, który trafia się z szansą p, powinien zająć log2(1/p) bitów.
//
//        szansa    1/2    1/4    1/16    1/256    1/4096
//        bity       1      2      4        8        12
//
//   Zysk jest wtedy, gdy jedne bajty są dużo częstsze od innych. Gdy wszystkie są równie
//   częste, każdy kosztuje 8 bitów i nie da się nic skrócić.
//
// JAK ZAPISAĆ NP. 2,3 BITA?
//   Zamiast dawać każdemu bajtowi osobny kod, trzymamy jedną liczbę x i "dokładamy" do
//   niej kolejne bajty. Zwykły zapis dziesiętny robi to samo: żeby dopisać cyfrę 7 do 12,
//   liczymy 12 * 10 + 7 = 127. Liczba urosła 10 razy, bo każda cyfra ma szansę 1/10.
//   W rANS częsty bajt powiększa x tylko trochę, a rzadki bardzo.
//
// TABELA
//   Dzielimy 4096 miejsc między bajty, proporcjonalnie do tego, jak często występują.
//   Bajt dostaje `freq` miejsc, zaczynając od `start`. Przykład dla "AAAB":
//
//        A: freq 3072, start 0          miejsca    0..3071
//        B: freq 1024, start 3072       miejsca 3072..4095
//
// DOPISANIE BAJTU (pakowanie)
//        x = (x / freq) * 4096 + start + (x % freq)
//   Liczba rośnie około 4096/freq razy: dla A 1,33 raza (0,4 bita), dla B 4 razy (2 bity).
//
// ODCZYTANIE BAJTU (rozpakowanie), czyli to samo wstecz
//        miejsce = x % 4096             od razu wiadomo, czyje to miejsce, więc jaki to bajt
//        x = freq * (x / 4096) + miejsce - start
//
//   Przykład: x = 100000, dopisujemy B:  (100000/1024)*4096 + 3072 + 100000%1024 = 401056.
//   Odczyt:   401056 % 4096 = 3744, to miejsce B.  1024*(401056/4096) + 3744 - 3072 = 100000.
//
// ŻEBY x SIĘ MIEŚCIŁO
//   x ma zawsze od 2^16 do 2^32. Gdy przy pakowaniu miałoby urosnąć za bardzo, najpierw
//   odkładamy jego dolne 16 bitów do pliku. Przy odczycie, gdy x spadnie poniżej 2^16,
//   dobieramy 16 bitów z powrotem.
//
// DWA SZCZEGÓŁY
//   - Odczyt cofa kroki pakowania, więc pakujemy od ostatniego bajtu do pierwszego.
//     Dzięki temu rozpakowanie idzie już normalnie, od początku.
//   - Używamy czterech liczb x na zmianę (bajt 0 -> x0, bajt 1 -> x1, ... bajt 4 -> x0).
//     Procesor liczy je wtedy częściowo równocześnie.
//
// ZAPIS W PLIKU
//   rozmiar danych (4 bajty), potem porcje po 65536 bajtów danych (ostatnia krótsza).
//   Każda porcja ma własną tabelę i zaczyna się od bajtu rodzaju:
//
//     0  bez zmian:  same bajty
//     1  jeden bajt: ten bajt, powtórzony na całą porcję
//     2  rANS:       rozmiar reszty (4)
//                    32 bajty mapy: bit b%8 bajtu b/8 mówi, czy bajt b występuje
//                    freq każdego występującego bajtu: 1 bajt, gdy < 128, inaczej
//                       dwa: (freq % 128) + 128, freq / 128
//                    x0 x1 x2 x3 (po 4), potem odłożone liczby po 2 bajty

#pragma once
#include <algorithm>
#include <array>

#include <qoc/bytes.hpp>

namespace qoc::rans {

constexpr std::uint32_t places = 4096;
constexpr std::uint32_t lowest = 1u << 16;  // najmniejsze dozwolone x
constexpr size_t portionSize = 65536;

enum Kind : Byte { Unchanged, OneByte, Shortened };

using Table = std::array<std::uint32_t, 256>;

// Rozdziela 4096 miejsc. Każdy występujący bajt dostaje co najmniej jedno.
inline Table shareOut(const Table& counts, size_t total) {
    Table freq{};
    int left = places;
    for (size_t b = 0; b < 256; ++b) {
        if (counts[b] == 0) continue;
        freq[b] = std::max<std::uint32_t>(1, static_cast<std::uint32_t>(std::uint64_t{counts[b]} * places / total));
        left -= static_cast<int>(freq[b]);
    }
    // Zaokrąglanie zostawia różnicę. Wyrównuje ją najczęstszy bajt, bo to najmniej szkodzi.
    while (left != 0) {
        auto& largest = *std::ranges::max_element(freq);
        const int change = std::max(left, -static_cast<int>(largest / 2));
        largest += static_cast<std::uint32_t>(change);
        left -= change;
    }
    return freq;
}

inline void packPortion(View in, Bytes& out) {
    Table counts{};
    for (const Byte b : in) ++counts[b];
    if (counts[in[0]] == in.size()) {
        put(out, OneByte, 1);
        put(out, in[0], 1);
        return;
    }

    const Table freq = shareOut(counts, in.size());
    Table start{};
    for (size_t b = 1; b < 256; ++b) start[b] = start[b - 1] + freq[b - 1];

    Bytes body(32);
    for (size_t b = 0; b < 256; ++b) {
        if (freq[b] == 0) continue;
        body[b / 8] |= static_cast<Byte>(1 << (b % 8));
        if (freq[b] < 128) put(body, freq[b], 1);
        else put(body, (freq[b] % 128 + 128) | (freq[b] / 128) << 8, 2);
    }

    std::array<std::uint32_t, 4> x;
    x.fill(lowest);
    std::vector<std::uint16_t> setAside;
    setAside.reserve(in.size() / 2);
    for (size_t i = in.size(); i-- > 0;) {
        auto& now = x[i % 4];
        const std::uint32_t f = freq[in[i]];
        if (now / (lowest / places * lowest) >= f) {  // po dopisaniu nie zmieściłoby się w 32 bitach
            setAside.push_back(static_cast<std::uint16_t>(now));
            now >>= 16;
        }
        now = now / f * places + start[in[i]] + now % f;
    }
    for (const auto value : x) put(body, value, 4);

    if (body.size() + 2 * setAside.size() + 4 >= in.size()) {  // nie opłaciło się
        put(out, Unchanged, 1);
        append(out, in);
        return;
    }
    put(out, Shortened, 1);
    put(out, body.size() + 2 * setAside.size(), 4);
    append(out, body);
    for (size_t i = setAside.size(); i-- > 0;) put(out, setAside[i], 2);
}

inline bool unpackPortion(Reader& in, std::span<Byte> out) {
    const size_t kind = in.byte();
    if (kind == OneByte) {
        std::ranges::fill(out, static_cast<Byte>(in.byte()));
        return !in.failed;
    }
    if (kind == Unchanged) {
        std::ranges::copy(in.take(out.size()), out.begin());
        return !in.failed;
    }
    if (kind != Shortened) return false;

    Reader body(in.take(in.number(4)));
    const View present = body.take(32);
    if (body.failed) return false;

    // Dla każdego z 4096 miejsc: czyje jest i co dodać, żeby cofnąć krok. Wszystko w jednej liczbie,
    // żeby wystarczył jeden odczyt z pamięci: bajt (8 bitów), offset (12 bitów), freq (12 bitów).
    std::array<std::uint32_t, places> table;
    size_t filled = 0;
    for (size_t b = 0; b < 256; ++b) {
        if ((present[b / 8] >> (b % 8) & 1) == 0) continue;
        size_t freq = body.byte();
        if (freq >= 128) freq = freq - 128 + body.byte() * 128;
        if (freq == 0 || freq > places - filled) return false;
        for (size_t i = 0; i < freq; ++i) table[filled++] = static_cast<std::uint32_t>(freq << 20 | i << 8 | b);
    }
    if (filled != places) return false;

    std::array<std::uint32_t, 4> x;
    for (auto& value : x) value = static_cast<std::uint32_t>(body.number(4));
    if (body.failed) return false;
    const View setAside = body.take(body.left());
    const Byte* next = setAside.data();
    const Byte* const end = next + setAside.size();

    // Cofa jeden krok. Dokłada 16 bitów bez `if`, bo procesor nie umiałby zgadnąć, kiedy są potrzebne.
    auto step = [&](std::uint32_t& now) {
        const std::uint32_t place = table[now % places];
        now = (place >> 20) * (now / places) + (place >> 8 & 0xFFF);
        return static_cast<Byte>(place);
    };
    size_t i = 0;
    for (; i + 4 <= out.size() && end - next >= 8; i += 4) {
        for (size_t j = 0; j < 4; ++j) out[i + j] = step(x[j]);
        for (size_t j = 0; j < 4; ++j) {
            const std::uint32_t more = x[j] << 16 | load<std::uint16_t>(next);
            const bool low = x[j] < lowest;
            x[j] = low ? more : x[j];
            next += 2 * low;
        }
    }
    for (; i < out.size(); ++i) {  // końcówka, ze sprawdzaniem, czy są jeszcze bajty
        std::uint32_t& now = x[i % 4];
        out[i] = step(now);
        if (now < lowest && end - next >= 2) {
            now = now << 16 | load<std::uint16_t>(next);
            next += 2;
        }
    }

    // Po odczytaniu wszystkiego każde x musi wrócić do wartości, od której zaczęło pakowanie.
    return next == end && std::ranges::all_of(x, [](std::uint32_t value) { return value == lowest; });
}

inline void pack(View in, Bytes& out) {
    put(out, in.size(), 4);
    for (size_t i = 0; i < in.size(); i += portionSize) packPortion(in.subspan(i, std::min(portionSize, in.size() - i)), out);
}

inline bool unpack(Reader& in, Bytes& out, size_t maxSize) {
    const size_t size = in.number(4);
    if (in.failed || size > maxSize) return false;
    out.resize(size);
    for (size_t i = 0; i < size; i += portionSize)
        if (!unpackPortion(in, std::span(out).subspan(i, std::min(portionSize, size - i)))) return false;
    return true;
}

}  // namespace qoc::rans
