// QOC - Quite OK Compression
//
// Dokładny opis formatu: qoc-specification.pdf. W skrócie:
//
//   plik = nagłówek (12 bajtów) + chunki
//
//   Dane dzielimy na chunki. Każdy może mieć inną wielkość, bo nowy zaczyna
//   się tam, gdzie zmienia się rodzaj danych. Chunk ma własny nagłówek (18 bajtów):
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
//                     kk = 1, 2, 3: odległość zajmuje 1, 2 albo 4 bajty
//                     kk = 0: odległość taka sama jak w poprzednim COPY
//
// Gdy n ma same jedynki, za pierwszym bajtem stoi jeszcze bajt `extra` i dodaje się go do
// liczby jednostek. Przy krótszych blokach tego bajtu nie ma.
//
// Każdy rodzaj części bloków trafia do osobnego ciągu: pierwsze bajty do jednego, odległości do
// innego, nowe dane do jeszcze innego. W takim ciągu bajty są do siebie podobne, więc dobrze się
// skracają kodami Huffmana, patrz huffman.hpp.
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
#include <qoc/huffman.hpp>

namespace qoc {

constexpr std::string_view magic = "qoc";
constexpr size_t headerSize = 12, chunkHeaderSize = 18;
constexpr size_t maxUnit = 255;
constexpr size_t maxChunk = 64u << 20;

enum Tag : Byte { Data = 0b00'000000, Copy2 = 0b010'00000, Diff = 0b011'00000, Copy = 0b1'0000000 };

// Rodzaje części bloków. Każdy ma osobny ciąg, a odległości nawet osobny dla każdego bajtu.
// Po DATA prawie nigdy nie stoi drugi DATA, więc następny pierwszy bajt łatwiej odgadnąć i też ma swój ciąg.
enum Part { Tags, TagsAfterData, Extra, Differences, Distance1, Distance2, Distance4 = Distance2 + 2, Fresh = Distance4 + 4, partCount };

// Na ilu bajtach jest odległość w bloku COPY z danym polem kk?
constexpr std::array<size_t, 4> distanceBytes{0, 1, 2, 4};
// Ciąg dla bajtu numer `i` tej odległości, od najmłodszego.
constexpr Part distancePart(size_t kk, size_t i) { return Part((kk == 1 ? Distance1 : kk == 2 ? Distance2 : Distance4) + i); }

// Nowe jednostki z DATA mogą trafić do jednego ciągu albo do 16. Wtedy ciąg wybiera bajt leżący
// w tym samym miejscu poprzedniej jednostki, a dokładnie jego 4 starsze bity: sąsiednie piksele
// i próbki dźwięku są podobne, więc w każdym ciągu leżą bajty bliskie sobie i lepiej się skracają.
constexpr size_t freshKinds = 16;
constexpr size_t kindOf(Byte neighbour) { return neighbour >> 4; }

constexpr size_t maxData = 64;
constexpr size_t maxCount = 287;      // COPY, COPY2: 32 + extra
constexpr size_t maxDiffCount = 271;  // DIFF: 16 + extra
constexpr size_t maxDistance = ~std::uint32_t{0};

enum class Filter : Byte { None, X86, Delta, UnitByte, UnitByteStep, Predict16 };

// Ustawienia jednego chunka, zapisane w jego nagłówku.
struct ChunkSettings {
    size_t unit = 1;
    Filter filter = Filter::None;
    size_t step = 1;  // w jednostkach; przy filtrze delta jednostka to zawsze 1 bajt
    size_t phase = 0;  // UnitByte: który bajt jednostki odejmujemy; Predict16: od którego bajtu zaczynają się liczby
    bool splitFresh = false;  // nowe jednostki w 16 ciągach, patrz kindOf
    bool linked = false;      // może kopiować z wcześniejszych chunków
    bool operator==(const ChunkSettings&) const = default;
};

// Filtr x86. W programach skoki i odwołania do danych podają odległość do celu, więc te
// z różnych miejsc do tego samego celu mają różne liczby. Po dodaniu pozycji wszystkie
// podają to samo miejsce i COPY może je skopiować. Inne dane filtr prawie zawsze omija,
// bo zmienia tylko liczby, których najstarszy bajt to 00 albo FF.
//
// Ile bajtów rozkazu stoi przed odległością? 0: to nie jest taki rozkaz.
constexpr Byte x86Opcode(Byte a, Byte b, Byte c) {
    const bool jump = (a & 0xFE) == 0xE8;                                                                // E8 i E9: wywołanie i skok
    const bool jumpIf = (a == 0x0F) & ((b & 0xF0) == 0x80);                                              // 0F 80 do 0F 8F: skok z warunkiem
    const bool known = (b == 0x8B) | (b == 0x8D) | (b == 0x89) | (b == 0x3B) | (b == 0x03);              // mov, lea, mov, cmp, add
    const bool address = ((a & 0xF8) == 0x48) & known & ((c & 0xC7) == 0x05);                            // 48 do 4F: rozkaz na danych pod adresem
    return static_cast<Byte>(jump | jumpIf << 1 | address * 3);
}
inline void x86Filter(std::span<Byte> data, bool forward) {
    // Najpierw w 64 kolejnych miejscach zapisujemy wynik x86Opcode. Tę prostą pętlę bez `if` kompilator zamienia
    // na działania na wielu bajtach naraz. Potem idziemy już tylko po miejscach, gdzie wynik nie jest zerem.
    constexpr size_t block = 64;
    std::array<Byte, block> found;
    const size_t end = data.size() < 7 ? 0 : data.size() - 6;  // rozkaz i liczba muszą się zmieścić
    size_t next = 0;  // miejsca przed tym już obsłużone
    for (size_t start = 0; start < end; start += block) {
        const size_t count = std::min(block, end - start);
        const Byte* code = &data[start];
        for (size_t k = 0; k < count; ++k) found[k] = x86Opcode(code[k], code[k + 1], code[k + 2]);
        for (size_t group = 0; group < count; group += 8) {
            auto marks = load<std::uint64_t>(&found[group]);
            if (count - group < 8) marks &= (std::uint64_t{1} << 8 * (count - group)) - 1;
            for (; marks != 0; marks &= ~(std::uint64_t{255} << std::countr_zero(marks) / 8 * 8)) {
                const size_t k = group + static_cast<size_t>(std::countr_zero(marks)) / 8;
                if (start + k < next) continue;
                const size_t i = start + k + found[k];
                const auto jump = load<std::uint32_t>(&data[i]);
                const auto position = static_cast<std::uint32_t>(i);
                const std::uint32_t changed = ((forward ? jump + position : jump - position) & 0x01FFFFFF) << 7;
                // Najstarszy bajt ma być zawsze 00 albo FF, więc powtarzamy w nim bit 24.
                if (jump >> 24 == 0x00 || jump >> 24 == 0xFF) store(&data[i], static_cast<std::uint32_t>(static_cast<std::int32_t>(changed) >> 7));
                next = i + 4;  // zawsze, żeby w obie strony trafiać w te same miejsca
            }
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
    if (back >= 16 && bytes + 32 <= room) {
        std::memcpy(target, source, 16);  // większość kopii ma do 32 bajtów, więc to zwykle wszystko
        std::memcpy(target + 16, source + 16, 16);
        for (size_t i = 32; i < bytes; i += 16) std::memcpy(target + i, source + i, 16);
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

// Ciągi jednego chunka po rozpakowaniu. Za każdym leży jeszcze huffman::spare zer.
struct Streams {
    std::array<Bytes, Fresh + freshKinds> bytes;
    std::vector<std::uint16_t> distance2;  // odległości złożone z osobnych ciągów
    std::vector<std::uint32_t> distance4;

    size_t size(size_t part) const { return bytes[part].size() - huffman::spare; }
    const Byte* at(size_t part) const { return bytes[part].data(); }

    bool unpack(View in, size_t chunkSize, bool splitFresh) {
        Reader packed(in);
        for (size_t i = 0; i < Fresh + freshKinds; ++i) {
            if (i > Fresh && !splitFresh) bytes[i].assign(huffman::spare, 0);
            else if (!huffman::unpack(packed, bytes[i], 2 * chunkSize)) return false;
        }
        if (size(Distance2 + 1) != size(Distance2)) return false;
        for (size_t i = 1; i < 4; ++i) if (size(Distance4 + i) != size(Distance4)) return false;
        distance2.resize(bytes[Distance2].size());
        distance4.resize(bytes[Distance4].size());
        const Byte *a = at(Distance2), *b = at(Distance2 + 1);
        for (size_t i = 0; i < distance2.size(); ++i) distance2[i] = static_cast<std::uint16_t>(a[i] | b[i] << 8);
        const Byte *c = at(Distance4), *d = at(Distance4 + 1), *e = at(Distance4 + 2), *f = at(Distance4 + 3);
        for (size_t i = 0; i < distance4.size(); ++i) distance4[i] = c[i] | d[i] << 8 | e[i] << 16 | std::uint32_t{f[i]} << 24;
        return packed.finished();
    }
};

// Odtwarza bloki jednego chunka. `Fixed` to wielkość jednostki znana już przy kompilacji (szybszy kod) albo 0.
//
// Na zmianę: odczytaj do 64 bloków, potem je wykonaj. Dlaczego nie po jednym?
//   - Znając kilkadziesiąt odległości naprzód, możemy poprosić pamięć o dane, z których zaraz skopiujemy.
//     Inaczej procesor czekałby na nie przy prawie każdej kopii.
//   - Procesor zgaduje, którą stroną `if` pójdzie program, a pomyłka kosztuje go tyle co kilkanaście działań.
//     Rodzaju następnego bloku nie da się zgadnąć. Dlatego czytamy zawsze tak samo: nowe jednostki (może być
//     ich zero), a potem kopia, i wybieramy wartości bez `if`.
template <size_t Fixed>
bool decodeBlocks(const Streams& streams, std::span<Byte> out, const ChunkSettings& c, size_t before, auto&& needEarlier, auto&& ready) {
    const size_t unit = Fixed ? Fixed : c.unit;
    const size_t end = out.size() - out.size() % unit;

    // Miejsca, w których czytamy ciągi. Kończą się razem z chunkiem, co sprawdzamy po każdej grupie bloków:
    // w jednej grupie najwyżej wejdziemy w zera, które leżą za ciągiem.
    const Byte *tags = streams.at(Tags), *tagsAfterData = streams.at(TagsAfterData), *extra = streams.at(Extra), *near = streams.at(Distance1);
    const Byte *const endTags = tags + streams.size(Tags), *const endAfterData = tagsAfterData + streams.size(TagsAfterData), *const endExtra = extra + streams.size(Extra), *const endNear = near + streams.size(Distance1);
    const std::uint16_t *middle = streams.distance2.data(), *const endMiddle = middle + streams.size(Distance2);
    const std::uint32_t *far = streams.distance4.data(), *const endFar = far + streams.size(Distance4);
    View differences(streams.at(Differences), streams.size(Differences));
    std::array<const Byte*, freshKinds> fresh, endFresh;
    for (size_t k = 0; k < freshKinds; ++k) fresh[k] = streams.at(Fresh + k), endFresh[k] = fresh[k] + streams.size(Fresh + k);

    // Co zrobić: wziąć `data` nowych bajtów, a potem skopiować `length` bajtów leżących `back` bajtów wcześniej.
    struct Step {
        size_t data, length, back;
        bool diff;  // do skopiowanych bajtów dodać różnice
    };
    constexpr size_t group = huffman::spare;
    std::array<Step, group> steps;
    size_t planned = 0;  // tyle bajtów obejmują odczytane bloki
    size_t lastDistance = 1, secondDistance = 1;  // ostatnia i przedostatnia odległość z COPY
    bool afterData = false;  // poprzednia grupa skończyła się na DATA

    auto readStep = [&](Step& step) {
        size_t tag = afterData ? *tagsAfterData++ : *tags++;
        const bool isData = tag < 64;
        const size_t data = isData ? (tag + 1) * unit : 0;
        step = {data, 0, 0, false};
        if (data > end - planned) return false;
        planned += data;
        afterData = false;
        const size_t next = *tagsAfterData;
        if (isData && (next < 64 || planned == end)) {  // rzadko: drugi DATA albo koniec chunka
            afterData = true;
            return true;
        }
        tagsAfterData += isData;
        tag = isData ? next : tag;

        const size_t kind = tag >> 5;  // 2: COPY2, 3: DIFF, 4-7: COPY z polem kk od 0 do 3
        size_t distance, count;
        if (kind == 3) {
            distance = tag & 16 ? c.step : 1;
            count = (tag & 15) + 1;
            if (count == 16) count += *extra++;
        } else {
            count = (tag & 31) + 1;
            const bool longer = count == 32;
            count += longer ? *extra : 0;
            extra += longer;

            // Wybór z tabeli, a nie przez `?:`, bo niektóre kompilatory zrobiłyby z niego `if`.
            distance = std::array<size_t, 6>{secondDistance, 0, lastDistance, size_t{*near} + 1, size_t{*middle} + 1, size_t{*far} + 1}[kind - 2];
            near += kind == 5;
            middle += kind == 6;
            far += kind == 7;
            secondDistance = std::array{lastDistance, secondDistance}[kind == 4];
            lastDistance = distance;
        }
        const size_t length = count * unit, back = distance * unit;
        if (length > end - planned || back > before + planned) return false;
        step = {data, length, back, kind == 3};
        prefetch(out.data() + planned - back);
        planned += length;
        return true;
    };

    size_t to = 0;  // tyle bajtów już gotowych
    auto takeFresh = [&](size_t bytes) {
        Byte* target = out.data() + to;
        if (!c.splitFresh) {
            if (bytes > static_cast<size_t>(endFresh[0] - fresh[0])) return false;
            // Zawsze kopiujemy 16 bajtów, bo stała liczba jest szybsza, a nadmiar zaraz nadpiszą następne bloki.
            if (out.size() - to >= bytes + 16) {
                std::memcpy(target, fresh[0], 16);
                for (size_t i = 16; i < bytes; i += 16) std::memcpy(target + i, fresh[0] + i, 16);
            } else {
                std::copy_n(fresh[0], bytes, target);
            }
            fresh[0] += bytes;
        } else {
            for (size_t i = 0; i < bytes; ++i) {
                const size_t kind = kindOf(to + i >= unit ? *(target + i - unit) : 0);
                if (fresh[kind] == endFresh[kind]) return false;
                target[i] = *fresh[kind]++;
            }
        }
        to += bytes;
        return true;
    };
    auto copy = [&](const Step& step) {
        Byte* target = out.data() + to;
        if (step.back > to) {  // sięga do wcześniejszego chunka, więc może trzeba poczekać
            needEarlier(step.back - to, step.back > to + step.length ? step.back - to - step.length : 0);
            copyBack(target, step.back, step.length, step.length);  // dokładnie, bo dalej może jeszcze pisać inny wątek
        } else {
            copyBack(target, step.back, step.length, end - to);
        }
        to += step.length;
    };
    auto applyDiff = [&](const Step& step) {
        Byte* target = out.data() + to;
        const size_t used = (step.length + 1) / 2;
        if (used > differences.size()) return false;
        if (step.back > to) needEarlier(step.back - to, step.back > to + step.length ? step.back - to - step.length : 0);
        if (step.back >= 16 && step.back <= to && end - to >= step.length + 16) addDifferences(target, target - step.back, differences.data(), step.length);
        else for (size_t i = 0; i < step.length; ++i) target[i] = static_cast<Byte>((target - step.back)[i] + (differences[i / 2] >> (i % 2 * 4) & 15) - 8);
        differences = differences.subspan(used);
        to += step.length;
        return true;
    };

    size_t announced = 0;
    while (planned < end) {
        size_t count = 0;
        while (count < group && planned < end) if (!readStep(steps[count++])) return false;
        if (tags > endTags || tagsAfterData > endAfterData || extra > endExtra || near > endNear || middle > endMiddle || far > endFar) return false;
        for (const Step& step : std::span(steps).first(count)) {
            if ((!c.splitFresh || step.data > 0) && !takeFresh(step.data)) return false;
            if (step.diff) {
                if (!applyDiff(step)) return false;
            } else {
                copy(step);
            }
        }
        if (to - announced >= 1 << 14) ready(announced = to);  // nie za często, bo to kosztuje
    }

    // Wszystko musi być przeczytane do końca.
    return takeFresh(out.size() - end) && tags == endTags && tagsAfterData == endAfterData && extra == endExtra && near == endNear && middle == endMiddle && far == endFar
        && differences.empty() && fresh == endFresh;
}

// Dla częstych jednostek kompilator robi osobny, szybszy kod: woła job.operator()<Fixed>().
inline auto withUnit(size_t unit, auto&& job) {
    switch (unit) {
    case 1: return job.template operator()<1>();
    case 2: return job.template operator()<2>();
    case 3: return job.template operator()<3>();
    case 4: return job.template operator()<4>();
    default: return job.template operator()<0>();
    }
}

// Odtwarza dane jednego chunka, jeszcze bez cofania filtra. Zwraca false, gdy zawartość nie ma sensu.
//   before             ile bajtów łańcucha leży w pamięci tuż przed `out`
//   needEarlier(a, b)  czeka na bajty łańcucha, które leżą od a do b bajtów przed `out`
//   ready(n)           ogłasza, że gotowe jest n bajtów `out`
inline bool decodeChunk(View in, std::span<Byte> out, const ChunkSettings& c, size_t before, auto&& needEarlier, auto&& ready) {
    if (in.size() == out.size()) {
        std::ranges::copy(in, out.begin());
        return true;
    }
    // Wątek używa tej samej pamięci w kolejnych chunkach. Przydzielanie jej od nowa kosztuje dużo czasu.
    thread_local Streams streams;
    if (!streams.unpack(in, out.size(), c.splitFresh)) return false;
    return withUnit(c.unit, [&]<size_t Fixed>() { return decodeBlocks<Fixed>(streams, out, c, before, needEarlier, ready); });
}

inline void undoFilter(std::span<Byte> data, const ChunkSettings& c) {
    if (c.filter == Filter::X86) x86Filter(data, false);
    if (c.filter == Filter::Delta) deltaInverse(data, c.step);
    if (c.filter == Filter::UnitByteStep) stepFilter(data, c.step * c.unit, false);
    if (c.filter == Filter::UnitByte || c.filter == Filter::UnitByteStep) unitByteFilter(data, c.unit, c.phase, false);
    if (c.filter == Filter::Predict16) predict16Filter(data, c.step, c.phase, false);
}

// Co jest w pliku? Zapisane w nagłówku zaraz po "qoc".
enum Content : Byte { Plain = 0, Folder = 1, Encrypted = 2 };

// Plik zaszyfrowany hasłem ma własny nagłówek. Opis i szyfrowanie są w qoc_crypt.hpp.
constexpr size_t encryptedHeaderSize = 36;
constexpr std::uint64_t encryptedSize(std::uint64_t inside) {  // `inside`: wielkość pliku w środku
    return encryptedHeaderSize + inside + 16 * ((inside >> 20) + (inside % (1 << 20) != 0));
}
inline bool isEncrypted(View in) {
    return in.size() >= encryptedHeaderSize && std::equal(magic.begin(), magic.end(), in.begin()) && in[magic.size()] == Encrypted;
}

// Czy dane zaczynają się jak plik QOC: znaki "qoc" i flagi, z których używamy tylko dwóch bitów?
inline bool hasHeader(View in) {
    return in.size() >= headerSize && std::equal(magic.begin(), magic.end(), in.begin()) && in[magic.size()] <= Folder;
}

// Czy to cały plik QOC, czy tylko jego początek? Pliki innego rodzaju uznaje za całe.
inline bool isWhole(View in) {
    const size_t start = std::min(in.size(), magic.size());
    if (start == magic.size() && in.size() > start && std::equal(magic.begin(), magic.end(), in.begin()) && in[start] == Encrypted)
        return isEncrypted(in) && in.size() >= encryptedSize(Reader(in.subspan(4)).number(8));
    if (in.size() >= headerSize ? !hasHeader(in) : !std::equal(in.begin(), in.begin() + static_cast<std::ptrdiff_t>(start), magic.begin())) return true;
    Reader reader(in);
    reader.take(magic.size() + 1);
    const std::uint64_t size = reader.number(8);
    for (std::uint64_t done = 0; done < size && !reader.failed;) {
        const size_t bytes = reader.number(4), chunk = reader.number(4);
        reader.take(chunkHeaderSize - 8);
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
    bool archive = false;  // dane to folder, patrz qoc_archive.hpp
    std::uint64_t size = 0;  // po rozpakowaniu
    std::vector<Chunk> chunks;
};

inline std::expected<File, std::string_view> open(View in) {
    if (in.size() < headerSize || !std::equal(magic.begin(), magic.end(), in.begin())) return std::unexpected("to nie jest plik QOC");
    if (in[magic.size()] == Encrypted) return std::unexpected("plik jest zaszyfrowany hasłem");
    if (!hasHeader(in)) return std::unexpected("plik zrobiła inna wersja QOC albo jest uszkodzony (flagi)");

    Reader reader(in.subspan(magic.size()));
    File file;
    const size_t content = reader.byte();
    if (content > Folder) return std::unexpected("to nie jest plik QOC");
    file.archive = content == Folder;
    file.size = reader.number(8);

    std::uint64_t start = 0;
    while (reader.left() > 0 && !reader.failed) {
        const size_t bytes = reader.number(4), chunkSize = reader.number(4);
        const auto sum = static_cast<std::uint32_t>(reader.number(4));
        ChunkSettings c;
        c.unit = reader.byte();
        const size_t filter = reader.byte();
        c.filter = static_cast<Filter>(filter);
        c.phase = reader.byte();
        const size_t flags = reader.byte();
        c.linked = flags & 1;
        c.splitFresh = flags & 2;
        c.step = reader.number(2);
        const bool unitByte = c.filter == Filter::UnitByte || c.filter == Filter::UnitByteStep;
        const bool phaseOk = unitByte ? (c.unit == 3 || c.unit == 4) && c.phase < c.unit : c.filter == Filter::Predict16 ? c.phase < 2 && c.step % 2 == 0 : c.phase == 0;
        if (chunkSize == 0 || chunkSize > maxChunk || c.unit == 0 || filter > 5 || flags > 3 || !phaseOk || (c.linked && file.chunks.empty()) || c.step == 0) return std::unexpected("plik jest uszkodzony (nagłówek chunka)");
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
        // Bez filtra sumę liczymy od razu, dopóki dane są jeszcze w szybkiej pamięci procesora.
        Checksum sum;
        const auto ready = [&](size_t n) {
            progress.set(i, n);
            if (chunk.settings.filter == Filter::None) sum.add(pieceOf(i).first(n));
        };
        const auto before = static_cast<size_t>(chunk.start - file.chunks[first + chain].start);
        if (!decodeChunk(chunk.content, pieceOf(i), chunk.settings, before, needEarlier, ready)) ok = false;
        progress.set(i, chunk.size);  // także po błędzie, żeby nikt nie czekał bez końca
        if (chunk.settings.filter == Filter::None && sum.finish(pieceOf(i)) != chunk.sum) ok = false;
    });
    inParallel(count, threads, [&](size_t i) {
        const File::Chunk& chunk = file.chunks[first + i];
        if (!ok || chunk.settings.filter == Filter::None) return;
        undoFilter(pieceOf(i), chunk.settings);
        if (checksum(pieceOf(i)) != chunk.sum) ok = false;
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
