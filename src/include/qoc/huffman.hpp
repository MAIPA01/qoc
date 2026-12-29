// Kody Huffmana - skracanie bajtów
//
// POMYSŁ
//   Zwykły bajt zawsze zajmuje 8 bitów. Jeśli jednak jedne bajty są dużo częstsze od innych,
//   opłaca się dać częstym krótkie kody, a rzadkim długie. Przykład dla "AAAABBCD":
//
//        A  0         4 razy po 1 bit
//        B  10        2 razy po 2 bity
//        C  110       1 raz    3 bity
//        D  111       1 raz    3 bity       razem 14 bitów zamiast 64
//
//   Żaden kod nie jest początkiem innego, więc wiadomo, gdzie kończy się jeden, a zaczyna następny.
//   U nas kod ma od 1 do 11 bitów.
//
// CO TRZEBA ZAPISAĆ
//   Tylko długości kodów. Same kody wynikają z długości: bajty ustawiamy od najkrótszego kodu
//   do najdłuższego, a przy równych długościach od mniejszego bajtu. Kody to kolejne liczby.
//
// ODCZYTANIE BAJTU
//   Tabela ma 2048 = 2^11 miejsc, tyle ile jest możliwych układów 11 bitów. W tej samej kolejności
//   co wyżej każdy bajt dostaje 2^(11 - długość) kolejnych miejsc. W przykładzie:
//
//        A  0...1023     B  1024...1535     C  1536...1791     D  1792...2047
//
//   Patrzymy na 11 następnych bitów jak na liczbę. Miejsce o tym numerze mówi, jaki to bajt
//   i ile bitów naprawdę zajął. O tyle idziemy dalej. Bity czytamy od najstarszego w bajcie.
//
// CZTERY CZĘŚCI
//   Porcję dzielimy na 4 kawałki, każdy z własnymi bitami. Procesor czyta je wtedy równocześnie,
//   zamiast czekać, aż się dowie, gdzie zaczyna się następny kod.
//
// ZAPIS W PLIKU
//   rozmiar danych (4 bajty), potem porcje po 65536 bajtów danych (ostatnia krótsza).
//   Każda porcja ma własne kody i zaczyna się od bajtu rodzaju:
//
//     0  bez zmian:  same bajty
//     1  jeden bajt: ten bajt, powtórzony na całą porcję
//     2  Huffman:    32 bajty mapy: bit b%8 bajtu b/8 mówi, czy bajt b występuje
//                    długość kodu każdego występującego bajtu, po 4 bity (najpierw młodsze)
//                    wielkości czterech części (po 2 bajty), potem te części

#pragma once
#include <algorithm>
#include <array>
#include <queue>

#include <qoc/bytes.hpp>

namespace qoc::huffman {

constexpr size_t longest = 11;  // najdłuższy kod w bitach
constexpr size_t places = 1 << longest;
constexpr size_t portionSize = 65536;

enum Kind : Byte { Unchanged, OneByte, Shortened };

using Counts = std::array<std::uint32_t, 256>;
using Lengths = std::array<Byte, 256>;  // 0: bajt nie występuje

// Która część porcji: `n` bajtów dzielimy na 4 równe kawałki, ostatnie mogą być krótsze.
constexpr size_t partStart(size_t n, size_t part) { return std::min(n, (n + 3) / 4 * part); }

// Dobiera długości kodów. Bierze dwa najrzadsze bajty i łączy je w parę, potem znowu dwa najrzadsze
// (para liczy się jak jeden bajt) i tak dalej. Każde połączenie wydłuża kody w środku o 1 bit.
inline Lengths chooseLengths(Counts counts) {
    struct Node {
        std::uint64_t count;
        size_t number;  // 0-255 to bajty, dalej pary
        bool operator>(const Node& other) const { return std::pair(count, number) > std::pair(other.count, other.number); }
    };
    while (true) {
        std::priority_queue<Node, std::vector<Node>, std::greater<>> nodes;
        for (size_t b = 0; b < 256; ++b) if (counts[b] > 0) nodes.push({counts[b], b});
        std::array<size_t, 512> parent{};
        size_t next = 256;
        while (nodes.size() > 1) {
            const Node a = nodes.top();
            nodes.pop();
            const Node b = nodes.top();
            nodes.pop();
            parent[a.number] = parent[b.number] = next;
            nodes.push({a.count + b.count, next++});
        }
        std::array<size_t, 512> depth{};
        for (size_t i = next - 1; i-- > 256;) depth[i] = depth[parent[i]] + 1;
        Lengths lengths{};
        size_t most = 0;
        for (size_t b = 0; b < 256; ++b)
            if (counts[b] > 0) most = std::max(most, depth[b] = depth[parent[b]] + 1), lengths[b] = static_cast<Byte>(depth[b]);
        if (most <= longest) return lengths;
        for (auto& count : counts) count = (count + 1) / 2;  // za długie: wyrównaj częstości i spróbuj znowu
    }
}

// Rozdaje bajtom miejsca w tabeli: give(bajt, pierwsze miejsce, ile miejsc). Zwraca, ile rozdano.
inline size_t shareOut(const Lengths& lengths, auto&& give) {
    std::array<size_t, longest + 2> start{};  // start[l]: pierwsze miejsce dla kodów o długości l
    for (const Byte length : lengths) if (length > 0) start[length + 1u] += places >> length;
    for (size_t l = 1; l < start.size(); ++l) start[l] += start[l - 1];
    if (start.back() != places) return start.back();
    for (size_t b = 0; b < 256; ++b)
        if (const size_t length = lengths[b]; length > 0) give(b, start[length], places >> length), start[length] += places >> length;
    return places;
}

inline void packPortion(View in, Bytes& out) {
    Counts counts{};
    for (const Byte b : in) ++counts[b];
    if (counts[in[0]] == in.size()) {
        put(out, OneByte, 1);
        put(out, in[0], 1);
        return;
    }

    const Lengths lengths = chooseLengths(counts);
    std::array<std::uint32_t, 256> code;
    shareOut(lengths, [&](size_t b, size_t place, size_t) { code[b] = static_cast<std::uint32_t>(place >> (longest - lengths[b])); });

    Bytes body(32, 0);
    size_t present = 0;
    for (size_t b = 0; b < 256; ++b) {
        if (lengths[b] == 0) continue;
        body[b / 8] |= static_cast<Byte>(1 << (b % 8));
        if (present++ % 2 == 0) body.push_back(lengths[b]);
        else body.back() |= static_cast<Byte>(lengths[b] << 4);
    }
    const size_t sizes = body.size();
    body.resize(sizes + 8);
    for (size_t part = 0; part < 4; ++part) {
        const size_t before = body.size();
        std::uint64_t bits = 0;  // bity, które czekają na zapisanie
        size_t waiting = 0;
        for (const Byte b : in.subspan(partStart(in.size(), part), partStart(in.size(), part + 1) - partStart(in.size(), part))) {
            bits = bits << lengths[b] | code[b];
            for (waiting += lengths[b]; waiting >= 8; waiting -= 8) body.push_back(static_cast<Byte>(bits >> (waiting - 8)));
        }
        if (waiting > 0) body.push_back(static_cast<Byte>(bits << (8 - waiting)));
        store(&body[sizes + 2 * part], static_cast<std::uint16_t>(body.size() - before));
    }

    const bool shorter = body.size() < in.size();
    put(out, shorter ? Shortened : Unchanged, 1);
    append(out, shorter ? View(body) : in);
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

    const View present = in.take(32);
    if (in.failed) return false;
    Lengths lengths{};
    size_t pair = 0, number = 0;
    for (size_t b = 0; b < 256; ++b) {
        if ((present[b / 8] >> (b % 8) & 1) == 0) continue;
        pair = number++ % 2 == 0 ? in.byte() : pair >> 4;
        lengths[b] = static_cast<Byte>(pair & 15);
        if (lengths[b] == 0 || lengths[b] > longest) return false;
    }
    struct Place { Byte length, byte; };
    std::array<Place, places> table;
    if (shareOut(lengths, [&](size_t b, size_t place, size_t count) { std::fill_n(&table[place], count, Place{lengths[b], static_cast<Byte>(b)}); }) != places) return false;

    std::array<size_t, 4> sizes, read{};  // read: ile bitów każdej części już przeczytano
    for (auto& size : sizes) size = in.number(2);
    std::array<View, 4> bits;
    for (size_t part = 0; part < 4; ++part) bits[part] = in.take(sizes[part]);
    if (in.failed) return false;

    // Najpierw szybko: 5 kodów na raz z każdej części, bo 5 * 11 bitów na pewno mieści się w 8 bajtach.
    const size_t count = out.size() - partStart(out.size(), 3), quarter = partStart(out.size(), 1);  // ostatnia część jest najkrótsza
    constexpr size_t together = 5;
    size_t done = 0;
    while (true) {
        size_t rounds = (count - done) / together;  // tyle rund na pewno nie wyjdzie poza dane
        for (size_t part = 0; part < 4; ++part) rounds = std::min(rounds, sizes[part] < read[part] / 8 + 8 ? 0 : (sizes[part] - read[part] / 8 - 8) / 7 + 1);
        if (rounds == 0) break;
        auto [read0, read1, read2, read3] = read;
        for (; rounds > 0; --rounds, done += together) {
            auto next = [&](size_t part, size_t at) { return loadBig(bits[part].data() + at / 8) << at % 8; };
            std::uint64_t bits0 = next(0, read0), bits1 = next(1, read1), bits2 = next(2, read2), bits3 = next(3, read3);
            Byte* to = &out[done];
            auto step = [&](std::uint64_t& now, size_t& at, size_t offset) {
                const Place place = table[now >> (64 - longest)];
                to[offset] = place.byte;
                now <<= place.length;
                at += place.length;
            };
            for (size_t i = 0; i < together; ++i) {
                step(bits0, read0, i);
                step(bits1, read1, i + quarter);
                step(bits2, read2, i + 2 * quarter);
                step(bits3, read3, i + 3 * quarter);
            }
        }
        read = {read0, read1, read2, read3};
    }
    // Końcówka po jednym kodzie. Za końcem części są same zera.
    for (size_t part = 0; part < 4; ++part) {
        const size_t end = partStart(out.size(), part + 1);
        for (size_t i = partStart(out.size(), part) + done; i < end; ++i) {
            size_t next = 0;
            for (size_t k = 0; k < 3; ++k) next = next << 8 | (read[part] / 8 + k < sizes[part] ? bits[part][read[part] / 8 + k] : 0);
            const Place place = table[next >> (24 - longest - read[part] % 8) & (places - 1)];
            out[i] = place.byte;
            read[part] += place.length;
        }
        if ((read[part] + 7) / 8 != sizes[part]) return false;  // wszystko musi być przeczytane
    }
    return true;
}

inline void pack(View in, Bytes& out) {
    put(out, in.size(), 4);
    for (size_t i = 0; i < in.size(); i += portionSize) packPortion(in.subspan(i, std::min(portionSize, in.size() - i)), out);
}

// Za rozpakowanymi danymi zostawia `spare` zer, żeby odczyt bloków mógł brać bajty bez sprawdzania.
constexpr size_t spare = 64;
inline bool unpack(Reader& in, Bytes& out, size_t maxSize) {
    const size_t size = in.number(4);
    if (in.failed || size > maxSize) return false;
    out.resize(size + spare);
    std::fill_n(out.begin() + static_cast<std::ptrdiff_t>(size), spare, Byte{0});
    for (size_t i = 0; i < size; i += portionSize)
        if (!unpackPortion(in, std::span(out).subspan(i, std::min(portionSize, size - i)))) return false;
    return true;
}

}  // namespace qoc::huffman
