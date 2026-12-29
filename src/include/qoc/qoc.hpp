// QOC - Quite OK Compression
//
// Dokładny opis formatu: qoc-specification.pdf. W skrócie:
//
//   plik = nagłówek (12 bajtów) + chunki
//
//   Dane dzielimy na niezależne chunki. Każdy może mieć inną wielkość, bo nowy zaczyna
//   się tam, gdzie zmienia się rodzaj danych. Chunk ma własny nagłówek (16 bajtów):
//     size   ile danych jest w chunku
//     unit   wielkość jednostki, czyli po ile bajtów liczymy (1..255)
//     filter przekształcenie danych przed pakowaniem: brak, x86, delta, bajt jednostki, bajt jednostki i krok,
//            przewidywanie 16-bitowe. Format nie wie, co jest w danych, filtr to tylko działanie na bajtach
//     step   krok: jak daleko wstecz leży podobna jednostka, np. szerokość obrazka
//   Jeśli zawartość ma tyle samo bajtów co dane, to są to dane bez zmian.
//
// Są cztery bloki. Pierwszy bajt mówi, co to za blok i ile obejmuje jednostek:
//
//   00nnnnnn   DATA   n+1 nowych jednostek, stoją zaraz dalej
//   010nnnnn   COPY2  jak COPY, ale z przedostatnią odległością; obie zamieniają się potem miejscami
//   011snnnn   DIFF   n+1 jednostek podobnych do wcześniejszych, po 4 bity na bajt
//                     s = 0: podobne do poprzedniej, s = 1: do tej sprzed `step` jednostek
//   1kknnnnn   COPY   skopiuj n+1 jednostek, które były już wcześniej
//                     kk to liczba bajtów odległości: 1, 2 albo 3
//                     kk = 0: odległość taka sama jak w poprzednim COPY
//
// Gdy n ma same jedynki, za pierwszym bajtem stoi jeszcze bajt `extra` i dodaje się go do
// liczby jednostek. Przy krótszych blokach tego bajtu nie ma.
//
// Części bloków trafiają do pliku na jeden z dwóch sposobów:
//   bez rANS   wszystkie po kolei, do jednego ciągu bajtów (najszybciej)
//   z rANS     każdy rodzaj części do osobnego ciągu, a każdy ciąg jest potem skracany.
//              Osobno, bo np. pierwsze bajty bloków są podobne do siebie, a nie do danych.
//
// W tym pliku jest format i rozpakowanie:   qoc::decode(plik)
// Pakowanie jest w qoc_encode.hpp:          qoc::encode(dane, ustawienia)
// Foldery są w qoc_archive.hpp. Folder to też zwykłe dane: lista plików i ich treść.

#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <expected>
#include <ranges>
#include <string_view>
#include <thread>
#include <utility>

#include <qoc/bytes.hpp>
#include <qoc/rans.hpp>

namespace qoc {

constexpr std::string_view magic = "qoc";
constexpr size_t headerSize = 12, chunkHeaderSize = 16;
constexpr size_t maxUnit = 255;
constexpr size_t maxChunk = 64u << 20;

enum Tag : Byte { Data = 0b00'000000, Copy2 = 0b010'00000, Diff = 0b011'00000, Copy = 0b1'0000000 };

// Rodzaje części bloków, czyli osobne ciągi przy rANS.
//   Po DATA prawie nigdy nie stoi drugi DATA, więc następny pierwszy bajt łatwiej odgadnąć.
//   Dlatego ma osobny ciąg. Tak samo osobno idzie każdy bajt odległości każdej wielkości.
enum Part { Tags, TagsAfterData, Extra, Differences, Distance1, Distance2, Distance3 = Distance2 + 2, Fresh = Distance3 + 4, partCount };

// Ciąg dla bajtu numer `i` (od najmłodszego) w odległości zapisanej na `size` bajtach.
constexpr Part distancePart(size_t size, size_t i) { return Part((size == 1 ? Distance1 : size == 2 ? Distance2 : Distance3) + i); }

// Nowe jednostki z DATA mogą trafić do jednego ciągu albo do 16. Wtedy ciąg wybiera bajt leżący
// w tym samym miejscu poprzedniej jednostki, a dokładnie jego 4 starsze bity: sąsiednie piksele
// i próbki dźwięku są podobne, więc w każdym ciągu leżą bajty bliskie sobie i lepiej się skracają.
constexpr size_t freshKinds = 16;
constexpr size_t kindOf(Byte neighbour) { return neighbour >> 4; }

constexpr size_t maxData = 64;
constexpr size_t maxCount = 287;      // COPY, COPY2: 32 + extra
constexpr size_t maxDiffCount = 271;  // DIFF: 16 + extra
constexpr size_t maxDistance = 1u << 24;                  // na 3 bajtach
constexpr size_t maxWideDistance = ~std::uint32_t{0};     // na 4 bajtach, patrz ChunkSettings::wide

enum class Filter : Byte { None, X86, Delta, UnitByte, UnitByteStep, Predict16 };

// Ustawienia jednego chunka, zapisane w jego nagłówku.
struct ChunkSettings {
    size_t unit = 1;
    Filter filter = Filter::None;
    size_t step = 1;  // w jednostkach; przy filtrze delta jednostka to zawsze 1 bajt
    size_t phase = 0;  // UnitByte: który bajt jednostki odejmujemy; Predict16: od którego bajtu zaczynają się liczby
    bool splitFresh = false;  // nowe jednostki w 16 ciągach, patrz kindOf
    bool linked = false;      // może kopiować z wcześniejszych chunków
    bool wide = false;        // największe odległości zajmują 4 bajty zamiast 3
    bool operator==(const ChunkSettings&) const = default;
};

// Filtr x86. W programach skoki i odwołania do danych podają odległość do celu, więc te
// z różnych miejsc do tego samego celu mają różne liczby. Po dodaniu pozycji wszystkie
// podają to samo miejsce i COPY może je skopiować. Inne dane filtr prawie zawsze omija,
// bo zmienia tylko liczby, których najstarszy bajt to 00 albo FF.
//
// Ile bajtów rozkazu stoi przed odległością? 0: to nie jest taki rozkaz.
inline size_t x86Opcode(const Byte* code) {
    if ((code[0] & 0xFE) == 0xE8) return 1;                         // E8 i E9: wywołanie i skok
    if (code[0] == 0x0F && (code[1] & 0xF0) == 0x80) return 2;      // 0F 80 do 0F 8F: skok z warunkiem
    if ((code[0] & 0xF8) == 0x48 && (code[2] & 0xC7) == 0x05)       // 48 do 4F: rozkaz na danych pod adresem
        for (const Byte known : {0x8B, 0x8D, 0x89, 0x3B, 0x03})     // mov, lea, mov, cmp, add
            if (code[1] == known) return 3;
    return 0;
}
inline void x86Filter(std::span<Byte> data, bool forward) {
    // Najpierw zaznaczamy w 64 kolejnych miejscach, gdzie może być taki rozkaz. Tę prostą pętlę kompilator
    // zamienia na działania na wielu bajtach naraz. Potem patrzymy już tylko na zaznaczone miejsca.
    constexpr size_t block = 64;
    std::array<Byte, block> marks;
    const size_t end = data.size() < 7 ? 0 : data.size() - 6;  // rozkaz i liczba muszą się zmieścić
    size_t next = 0;  // miejsca przed tym już obsłużone
    for (size_t start = 0; start < end; start += block) {
        const size_t count = std::min(block, end - start);
        const Byte* code = &data[start];
        for (size_t k = 0; k < count; ++k) {
            const Byte a = code[k], b = code[k + 1], d = code[k + 2];
            marks[k] = ((a & 0xFE) == 0xE8) | ((a == 0x0F) & ((b & 0xF0) == 0x80)) | (((a & 0xF8) == 0x48) & ((d & 0xC7) == 0x05));
        }
        for (size_t k = 0; k < count; ++k) {
            if (k % 8 == 0 && k + 8 <= count && load<std::uint64_t>(&marks[k]) == 0) {
                k += 7;
                continue;
            }
            size_t i = start + k;
            if (!marks[k] || i < next) continue;
            const size_t before = x86Opcode(&data[i]);
            if (before == 0) continue;
            i += before;
            const auto jump = load<std::uint32_t>(&data[i]);
            if (jump >> 24 == 0x00 || jump >> 24 == 0xFF) {
                const auto position = static_cast<std::uint32_t>(i);
                auto changed = (forward ? jump + position : jump - position) & 0x01FFFFFF;
                if (changed >> 24) changed |= 0xFF000000;
                for (int b = 0; b < 4; ++b) data[i + b] = static_cast<Byte>(changed >> (8 * b));
            }
            next = i + 4;  // zawsze, żeby w obie strony trafiać w te same miejsca
        }
    }
}

// Filtr bajtu jednostki. Wybrany bajt każdej jednostki odejmuje od dwóch bajtów obok niego. Gdy te
// bajty zmieniają się razem, zostają małe liczby. Działa dla jednostek po 3 i 4 bajty (przy 4 jeden
// bajt zostaje bez zmian). Pomaga na przykład w pikselach RGB.
inline void unitByteFilter(std::span<Byte> data, size_t unit, size_t chosen, bool forward) {
    for (size_t i = 0; i + unit <= data.size(); i += unit)
        for (const size_t other : {(chosen + 1) % unit, (chosen + unit - 1) % unit}) data[i + other] += static_cast<Byte>(forward ? -data[i + chosen] : data[i + chosen]);
}

// Od każdego bajtu odejmuje bajt sprzed `distance` bajtów. Drugi etap filtra UnitByteStep.
inline void stepFilter(std::span<Byte> data, size_t distance, bool forward) {
    if (forward) for (size_t i = data.size(); i-- > distance;) data[i] -= data[i - distance];
    else for (size_t i = distance; i < data.size(); ++i) data[i] += data[i - distance];
}

// Filtr przewidywania. Dane to liczby 16-bitowe. Zgaduje, że liczba zmieni się tak samo jak ostatnio:
// liczba = 2 * poprzednia - jeszcze wcześniejsza, i zostawia tylko pomyłkę. `step` to parzysta
// odległość w bajtach do poprzedniej liczby z tego samego ciągu, bo ciągi mogą się przeplatać.
// Pomaga na przykład w dźwięku: 2 dla mono, 4 dla stereo.
inline void predict16Filter(std::span<Byte> data, size_t step, size_t phase, bool forward) {
    auto read = [&](size_t i) { return static_cast<unsigned>(load<std::uint16_t>(&data[i])); };
    auto change = [&](size_t i) {
        const unsigned guess = i >= phase + 2 * step ? 2 * read(i - step) - read(i - 2 * step) : i >= phase + step ? read(i - step) : 0;
        const unsigned sample = forward ? read(i) - guess : read(i) + guess;
        store(&data[i], static_cast<std::uint16_t>(sample));
    };
    if (data.size() < phase + 2) return;
    const size_t samples = (data.size() - phase) / 2;
    if (forward) for (size_t k = samples; k-- > 0;) change(phase + 2 * k);
    else for (size_t k = 0; k < samples; ++k) change(phase + 2 * k);
}

// Filtr delta. Dla tabel, dźwięku i innych danych, w których co `step` bajtów powtarza się
// ten sam układ. Każdy bajt zamienia na różnicę względem bajtu sprzed `step` bajtów, a
// potem układa obok siebie wszystkie pierwsze bajty rekordów, wszystkie drugie i tak dalej.
//   rekordy  10 5 | 11 5 | 12 6     różnice  10 5 | 1 0 | 1 1     wynik  10 1 1  5 0 1
inline void deltaInverse(std::span<Byte> data, size_t step) {
    const Bytes in(data.begin(), data.end());
    size_t from = 0;
    for (size_t column = 0; column < step; ++column) {
        Byte value = 0;
        for (size_t i = column; i < data.size(); i += step) data[i] = value = static_cast<Byte>(value + in[from++]);
    }
}

// Wykonuje job(0), job(1), ... job(count-1), rozdzielając je między wątki.
inline void inParallel(size_t count, unsigned threads, auto&& job) {
    if (threads == 0) threads = std::max(1u, std::thread::hardware_concurrency());
    std::atomic<size_t> next = 0;
    auto work = [&] { for (size_t i; (i = next++) < count;) job(i); };
    std::vector<std::thread> helpers;
    for (size_t i = 1; i < std::min<size_t>(threads, count); ++i) helpers.emplace_back(work);
    work();
    for (auto& helper : helpers) helper.join();
}

// Ile bajtów każdego chunka już odtworzono? Dzięki temu wątek, który potrzebuje danych
// z wcześniejszego chunka, wie, czy musi poczekać na inny wątek.
class Progress {
public:
    explicit Progress(size_t chunks) : done_(chunks) {}
    void set(size_t chunk, size_t bytes) { done_[chunk].store(bytes, std::memory_order_release); }
    void waitFor(size_t chunk, size_t bytes) const {
        while (done_[chunk].load(std::memory_order_acquire) < bytes) std::this_thread::yield();
    }

private:
    std::vector<std::atomic<size_t>> done_;
};

// Kopiuje `bytes` bajtów, które leżą `back` bajtów przed `target`. Kopia może nachodzić na siebie.
// `room`: ile bajtów od `target` wolno nadpisać. Gdy jest miejsce, kopiujemy zawsze po 16 bajtów,
// bo to szybsze niż pilnowanie dokładnej długości; nadmiar zaraz i tak nadpiszą następne bloki.
inline void copyBack(Byte* target, size_t back, size_t bytes, size_t room) {
    const Byte* source = target - back;
    if (back >= 16 && bytes + 16 <= room) {
        for (size_t i = 0; i < bytes; i += 16) std::memcpy(target + i, source + i, 16);
    } else if (back >= bytes) {
        std::memcpy(target, source, bytes);
    } else if (back == 1) {
        std::memset(target, *source, bytes);
    } else {
        for (size_t i = 0; i < bytes; ++i) target[i] = source[i];
    }
}

// To samo co pętla w DIFF, ale po 16 bajtów naraz. Pisze do 15 bajtów za dużo.
inline void addDifferences(Byte* target, const Byte* source, const Byte* packed, size_t bytes) {
    for (size_t i = 0; i < bytes; i += 16) {
        std::array<Byte, 8> pairs;
        std::array<Byte, 16> low;
        std::memcpy(pairs.data(), packed + i / 2, 8);
        std::memcpy(low.data(), source + i, 16);
        for (size_t k = 0; k < 8; ++k) low[2 * k] += (pairs[k] & 15) - 8, low[2 * k + 1] += (pairs[k] >> 4) - 8;
        std::memcpy(target + i, low.data(), 16);
    }
}

// Odtwarza bloki jednego chunka. Z rANS każda część bloków ma swój strumień, a bez niego wszystkie
// czytają po kolei z tego samego.
template <bool Rans>
bool decodeBlocks(std::span<Reader> streams, std::span<Byte> out, const ChunkSettings& c, size_t before, auto&& needEarlier, auto&& ready) {
    // Kopie w zmiennych lokalnych, żeby kompilator mógł je trzymać w rejestrach.
    Reader tags = streams[0], afterDataTags, extra, differences, near, middle0, middle1, far0, far1, far2, far3;
    std::array<Reader, freshKinds> fresh;
    if constexpr (Rans) {
        afterDataTags = streams[TagsAfterData], extra = streams[Extra], differences = streams[Differences], near = streams[Distance1];
        middle0 = streams[Distance2], middle1 = streams[Distance2 + 1];
        far0 = streams[Distance3], far1 = streams[Distance3 + 1], far2 = streams[Distance3 + 2], far3 = streams[Distance3 + 3];
        std::ranges::copy(streams.subspan(Fresh), fresh.begin());
    }
    auto from = [&](Reader& stream) -> Reader& {
        if constexpr (Rans) return stream;
        else return tags;
    };

    const size_t unit = c.unit;
    const size_t end = out.size() - out.size() % unit;
    size_t lastDistance = 1, secondDistance = 1;  // ostatnia i przedostatnia odległość z COPY
    bool afterData = false;

    auto takeFresh = [&](size_t to, size_t bytes) {
        Byte* target = out.data() + to;
        if (!c.splitFresh) {
            Reader& stream = from(fresh[0]);
            const bool roomy = bytes <= 64 && stream.left() >= 64 && out.size() - to >= 64;
            const View taken = stream.take(bytes);
            if (roomy) std::memcpy(target, taken.data(), 64);  // stała długość jest szybsza, nadmiar nadpiszą następne bloki
            else std::ranges::copy(taken, target);
        } else if (unit == 1) {
            size_t previous = to > 0 ? target[-1] : 0;
            for (size_t i = 0; i < bytes; ++i) target[i] = static_cast<Byte>(previous = fresh[previous >> 4].byte());
        } else {
            for (size_t i = 0; i < bytes; ++i) target[i] = static_cast<Byte>(fresh[kindOf(to + i >= unit ? *(target + i - unit) : 0)].byte());
        }
    };

    size_t announced = 0;
    for (size_t to = 0; to < end;) {
        const size_t first = afterData ? from(afterDataTags).byte() : tags.byte();
        afterData = first < 64;
        if (afterData) {  // DATA
            const size_t bytes = (first + 1) * unit;
            if (bytes > end - to) return false;
            takeFresh(to, bytes);
            to += bytes;
            continue;
        }

        const Tag tag = first >= 128 ? Copy : Tag(first & 0b111'00000);
        const size_t field = tag == Diff ? 15 : 31;
        size_t count = (first & field) + 1;  // ile jednostek
        if (count > field) count += from(extra).byte();

        size_t distance = 1;  // skąd kopiować: ile jednostek wstecz
        if (tag == Copy) {
            const size_t distanceSize = first >> 5 & 3;
            if (distanceSize > 0) {
                secondDistance = lastDistance;
                if (distanceSize == 1) lastDistance = 1 + from(near).byte();
                if (distanceSize == 2) lastDistance = 1 + from(middle0).byte(), lastDistance += from(middle1).byte() << 8;
                if (distanceSize == 3) {
                    lastDistance = 1 + from(far0).byte(), lastDistance += from(far1).byte() << 8, lastDistance += from(far2).byte() << 16;
                    if (c.wide) lastDistance += from(far3).byte() << 24;
                }
            }
            distance = lastDistance;
        } else if (tag == Copy2) {
            std::swap(lastDistance, secondDistance);
            distance = lastDistance;
        } else if (first & 16) {
            distance = c.step;
        }

        const size_t bytes = count * unit, back = distance * unit;
        if (bytes > end - to) return false;
        if (back > to) {
            if (back > before + to) return false;
            needEarlier(back - to, back > to + bytes ? back - to - bytes : 0);
        }
        Byte* target = &out[to];
        if (tag == Diff) {
            Reader& stream = from(differences);
            const bool roomy = back >= 16 && back <= to && stream.left() >= bytes / 2 + 8 && end - to >= bytes + 16;
            const View packed = stream.take((bytes + 1) / 2);
            if (packed.empty()) return false;
            if (roomy) addDifferences(target, target - back, packed.data(), bytes);
            else for (size_t i = 0; i < bytes; ++i) target[i] = static_cast<Byte>((target - back)[i] + (packed[i / 2] >> (i % 2 * 4) & 15) - 8);
        } else {
            // Do wcześniejszego chunka sięgamy dokładnie, bo dalej może jeszcze pisać inny wątek.
            copyBack(target, back, bytes, back > to ? bytes : end - to);
        }
        to += bytes;
        if (to - announced >= 1 << 14) ready(announced = to);  // nie za często, bo to kosztuje
    }
    takeFresh(end, out.size() - end);

    // Wszystko musi być przeczytane do końca.
    const auto finished = [](const Reader& r) { return r.finished(); };
    if constexpr (!Rans) return tags.finished();
    for (const Reader& r : {tags, afterDataTags, extra, differences, near, middle0, middle1, far0, far1, far2, far3})
        if (!r.finished()) return false;
    return std::ranges::all_of(fresh, finished);
}

// Odtwarza dane jednego chunka, jeszcze bez cofania filtra. Zwraca false, gdy zawartość nie ma sensu.
//   before             ile bajtów łańcucha leży w pamięci tuż przed `out`
//   needEarlier(a, b)  czeka na bajty łańcucha, które leżą od a do b bajtów przed `out`
//   ready(n)           ogłasza, że gotowe jest n bajtów `out`
inline bool decodeChunk(View in, std::span<Byte> out, const ChunkSettings& c, bool useRans, size_t before, auto&& needEarlier, auto&& ready) {
    if (in.size() == out.size()) {
        std::ranges::copy(in, out.begin());
        return true;
    }
    Reader packed(in);
    if (!useRans) return decodeBlocks<false>(std::span(&packed, 1), out, c, before, needEarlier, ready);

    // Wątek używa tej samej pamięci w kolejnych chunkach. Przydzielanie jej od nowa kosztuje dużo czasu.
    thread_local std::array<Bytes, Fresh + freshKinds> parts;
    std::array<Reader, Fresh + freshKinds> readers;
    for (size_t i = 0; i < Fresh + (c.splitFresh ? freshKinds : 1); ++i) {
        if (i == Distance3 + 3 && !c.wide) continue;  // tego ciągu nie ma
        if (!rans::unpack(packed, parts[i], 2 * out.size())) return false;
        readers[i] = Reader(parts[i]);
    }
    return packed.finished() && decodeBlocks<true>(readers, out, c, before, needEarlier, ready);
}

inline void undoFilter(std::span<Byte> data, const ChunkSettings& c) {
    if (c.filter == Filter::X86) x86Filter(data, false);
    if (c.filter == Filter::Delta) deltaInverse(data, c.step);
    if (c.filter == Filter::UnitByteStep) stepFilter(data, c.step * c.unit, false);
    if (c.filter == Filter::UnitByte || c.filter == Filter::UnitByteStep) unitByteFilter(data, c.unit, c.phase, false);
    if (c.filter == Filter::Predict16) predict16Filter(data, c.step, c.phase, false);
}

// Plik zaszyfrowany hasłem ma flagi równe 4 i własny nagłówek. Opis i szyfrowanie są w qoc_crypt.hpp.
constexpr size_t encryptedFlag = 4, encryptedHeaderSize = 36;
constexpr std::uint64_t encryptedSize(std::uint64_t inside) {  // `inside`: wielkość pliku w środku
    return encryptedHeaderSize + inside + 16 * ((inside >> 20) + (inside % (1 << 20) != 0));
}
inline bool isEncrypted(View in) {
    return in.size() >= encryptedHeaderSize && std::equal(magic.begin(), magic.end(), in.begin()) && in[magic.size()] == encryptedFlag;
}

// Czy dane zaczynają się jak plik QOC: znaki "qoc" i flagi, z których używamy tylko dwóch bitów?
inline bool hasHeader(View in) {
    return in.size() >= headerSize && std::equal(magic.begin(), magic.end(), in.begin()) && in[magic.size()] <= 3;
}

// Czy to cały plik QOC, czy tylko jego początek? Pliki innego rodzaju uznaje za całe.
inline bool isWhole(View in) {
    const size_t start = std::min(in.size(), magic.size());
    if (start == magic.size() && in.size() > start && std::equal(magic.begin(), magic.end(), in.begin()) && in[start] == encryptedFlag)
        return isEncrypted(in) && in.size() >= encryptedSize(Reader(in.subspan(4)).number(8));
    if (in.size() >= headerSize ? !hasHeader(in) : !std::equal(in.begin(), in.begin() + static_cast<std::ptrdiff_t>(start), magic.begin())) return true;
    Reader reader(in);
    reader.take(magic.size() + 1);
    const std::uint64_t size = reader.number(8);
    for (std::uint64_t done = 0; done < size && !reader.failed;) {
        const size_t bytes = reader.number(4), chunk = reader.number(4);
        reader.take(8);
        reader.take(bytes);
        if (chunk == 0 && !reader.failed) return true;  // uszkodzony, a nie urwany: błąd zgłosi open()
        done += chunk;
    }
    return !reader.failed;
}

// Otwarty plik QOC: nagłówek i spis chunków, jeszcze spakowanych.
struct File {
    struct Chunk {
        std::uint64_t start;  // gdzie w danych się zaczyna
        size_t size;          // ile ma danych
        std::uint32_t sum;
        ChunkSettings settings;
        View content;
    };
    bool rans = false;
    bool archive = false;  // dane to folder, patrz qoc_archive.hpp
    std::uint64_t size = 0;  // po rozpakowaniu
    std::vector<Chunk> chunks;
};

inline std::expected<File, std::string_view> open(View in) {
    if (in.size() < headerSize || !std::equal(magic.begin(), magic.end(), in.begin())) return std::unexpected("to nie jest plik QOC");
    if (in[magic.size()] == encryptedFlag) return std::unexpected("plik jest zaszyfrowany hasłem");
    if (!hasHeader(in)) return std::unexpected("plik zrobiła inna wersja QOC albo jest uszkodzony (flagi)");

    Reader reader(in.subspan(magic.size()));
    File file;
    const size_t flags = reader.byte();
    file.rans = flags & 1;
    file.archive = flags & 2;
    file.size = reader.number(8);

    std::uint64_t start = 0;
    while (reader.left() > 0 && !reader.failed) {
        const size_t bytes = reader.number(4), chunkSize = reader.number(4);
        const auto sum = static_cast<std::uint32_t>(reader.number(4));
        ChunkSettings c;
        c.unit = reader.byte();
        const size_t filterByte = reader.byte(), filter = filterByte & 7;
        c.filter = static_cast<Filter>(filter);
        c.wide = filterByte & 8;
        c.splitFresh = filterByte & 16;
        c.linked = filterByte & 32;
        c.phase = filterByte >> 6;
        c.step = reader.number(2);
        const bool unitByte = c.filter == Filter::UnitByte || c.filter == Filter::UnitByteStep;
        const bool phaseOk = unitByte ? (c.unit == 3 || c.unit == 4) && c.phase < c.unit : c.filter == Filter::Predict16 ? c.phase < 2 && c.step % 2 == 0 : c.phase == 0;
        if (chunkSize == 0 || chunkSize > maxChunk || c.unit == 0 || filter > 5 || !phaseOk || (c.splitFresh && !file.rans) || (c.linked && file.chunks.empty()) || c.step == 0) return std::unexpected("plik jest uszkodzony (nagłówek chunka)");
        file.chunks.push_back({start, chunkSize, sum, c, reader.take(bytes)});
        start += chunkSize;
    }
    if (reader.failed) return std::unexpected("plik jest urwany");
    if (start != file.size) return std::unexpected("plik jest urwany albo uszkodzony (wielkość danych)");
    return file;
}

// Rozpakowuje `length` bajtów danych od miejsca `begin`. Rusza tylko te chunki, w których leżą,
// i wcześniejsze z tego samego łańcucha.
inline std::expected<Bytes, std::string_view> decodeRange(const File& file, std::uint64_t begin, std::uint64_t length, unsigned threads = 0) {
    if (begin > file.size || length > file.size - begin) return std::unexpected("plik jest uszkodzony (miejsce poza danymi)");
    if (length == 0) return Bytes{};
    // Ostatni chunk, który zaczyna się przed `begin` lub dokładnie tam, i ostatni potrzebny.
    auto chunkAt = [&](std::uint64_t place) {
        return static_cast<size_t>(std::ranges::upper_bound(file.chunks, place, {}, &File::Chunk::start) - file.chunks.begin()) - 1;
    };
    size_t first = chunkAt(begin);
    const size_t last = chunkAt(begin + length - 1);
    while (file.chunks[first].settings.linked) --first;
    const std::uint64_t start = file.chunks[first].start;

    Bytes out(file.chunks[last].start + file.chunks[last].size - start);
    std::atomic<bool> ok = true;
    const size_t count = last - first + 1;
    auto pieceOf = [&](size_t i) { return std::span(out).subspan(file.chunks[first + i].start - start, file.chunks[first + i].size); };
    auto check = [&](size_t i) { if (checksum(pieceOf(i)) != file.chunks[first + i].sum) ok = false; };

    // Najpierw wszystkie chunki bez cofania filtrów, bo następne mogą z nich kopiować. inParallel zaczyna
    // je po kolei, więc ten, na który czekamy, zawsze już pracuje albo jest gotowy.
    Progress progress(count);
    inParallel(count, threads, [&](size_t i) {
        const File::Chunk& chunk = file.chunks[first + i];
        size_t chain = i;  // pierwszy chunk łańcucha
        while (file.chunks[first + chain].settings.linked) --chain;
        const auto needEarlier = [&](size_t farther, size_t nearer) {
            const std::uint64_t from = chunk.start - farther, to = chunk.start - nearer;
            for (size_t k = i; k-- > chain;) {
                const File::Chunk& earlier = file.chunks[first + k];
                if (earlier.start < to) progress.waitFor(k, static_cast<size_t>(std::min<std::uint64_t>(to - earlier.start, earlier.size)));
                if (earlier.start <= from) break;
            }
        };
        const auto before = static_cast<size_t>(chunk.start - file.chunks[first + chain].start);
        if (!decodeChunk(chunk.content, pieceOf(i), chunk.settings, file.rans, before, needEarlier, [&](size_t n) { progress.set(i, n); })) ok = false;
        progress.set(i, chunk.size);  // także po błędzie, żeby nikt nie czekał bez końca
        if (chunk.settings.filter == Filter::None) check(i);
    });
    inParallel(count, threads, [&](size_t i) {
        const File::Chunk& chunk = file.chunks[first + i];
        if (!ok || chunk.settings.filter == Filter::None) return;
        undoFilter(pieceOf(i), chunk.settings);
        check(i);
    });
    if (!ok) return std::unexpected("plik jest uszkodzony (suma kontrolna się nie zgadza)");
    out.resize(begin - start + length);
    out.erase(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(begin - start));
    return out;
}

inline std::expected<Bytes, std::string_view> decode(View in, unsigned threads = 0) {
    const auto file = open(in);
    if (!file) return std::unexpected(file.error());
    return decodeRange(*file, 0, file->size, threads);
}

}  // namespace qoc
