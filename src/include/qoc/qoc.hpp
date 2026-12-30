// QOC - Quite OK Compression
//
// The exact description of the format: docs/qoc-specification-en.pdf. In short:
//
//   file = header (12 bytes) + chunks
//
//   The data is divided into chunks. Their sizes may differ, because a new one starts
//   where the kind of data changes. A chunk has a header of its own (18 bytes):
//     size   how much data the chunk holds
//     unit   the size of a unit, that is how many bytes we count as one (1..255)
//     filter a change made to the data before packing: none, x86, delta, unit byte, unit byte and step,
//            16-bit prediction, ARM64. The format does not know what the data is; a filter is only an operation on bytes
//     step   how far back a similar unit lies, for example the width of an image
//   If the content has as many bytes as the data, it is the data itself, unchanged.
//
// There are four blocks. The first byte tells which block it is and how many units it covers:
//
//   00nnnnnn   DATA   n+1 new units
//   010nnnnn   COPY2  like COPY, but with the second to last distance; the two then swap places
//   011snnnn   DIFF   n+1 units similar to earlier ones, 4 bits per byte
//                     s = 0: similar to the previous unit, s = 1: to the one `step` units back
//   1kknnnnn   COPY   copy n+1 units that were there before
//                     kk = 1, 2, 3: the distance takes 1, 2 or 4 bytes
//                     kk = 0: the same distance as in the previous COPY
//
// If all bits of n are 1, there is one more byte, `extra`, which is added to the number of units.
// Shorter blocks do not have it.
//
// Each kind of part goes to its own stream: first bytes to one, distances to another, new data
// to yet another. The bytes in such a stream resemble each other, so Huffman codes make them
// a lot shorter, see huffman.hpp.
//
// This file has the format and unpacking:   qoc::decode(file)
// Packing is in qoc_encode.hpp:             qoc::encode(data, settings)
// Folders are in qoc_archive.hpp. A folder is plain data too: a list of files and their contents.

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

// The kinds of parts of blocks. Each has its own stream, and distances even one for every byte.
// A DATA is hardly ever followed by another DATA, so the next first byte is easier to guess and has its own stream too.
enum Part { Tags, TagsAfterData, Extra, Differences, Distance1, Distance2, Distance4 = Distance2 + 2, Fresh = Distance4 + 4, partCount };

// How many bytes does the distance in a COPY with this kk take?
constexpr std::array<size_t, 4> distanceBytes{0, 1, 2, 4};
// The stream for byte number `i` of that distance, starting with the lowest.
constexpr Part distancePart(size_t kk, size_t i) { return Part((kk == 1 ? Distance1 : kk == 2 ? Distance2 : Distance4) + i); }

// New units of DATA go either to one stream or to 16. In that case the stream is chosen by the byte at the
// same place of the previous unit, more precisely by its 4 high bits: neighbouring pixels and sound samples
// are similar, so each stream holds bytes close to each other, and they get shorter.
constexpr size_t freshKinds = 16;
constexpr size_t kindOf(Byte neighbour) { return neighbour >> 4; }

constexpr size_t maxData = 64;
constexpr size_t maxCount = 287;      // COPY, COPY2: 32 + extra
constexpr size_t maxDiffCount = 271;  // DIFF: 16 + extra
constexpr size_t maxDistance = ~std::uint32_t{0};

enum class Filter : Byte { None, X86, Delta, UnitByte, UnitByteStep, Predict16, Arm64, Parts };

// The settings of one chunk, stored in its header.
struct ChunkSettings {
    size_t unit = 1;
    Filter filter = Filter::None;
    size_t step = 1;  // in units; with the delta filter a unit is always 1 byte; Parts: which bytes of a block start a part
    size_t phase = 0;  // UnitByte: which byte of a unit we subtract; Predict16: the byte at which the numbers start; Parts: see partsBlock
    bool splitFresh = false;  // new units in 16 streams, see kindOf
    bool linked = false;      // may copy from earlier chunks
    bool operator==(const ChunkSettings&) const = default;
};

// The x86 filter. In programs, jumps and references to data give the distance to their target, so those
// from different places to the same target hold different numbers. Once the position is added, they all
// name the same place and COPY can copy them. The filter hardly ever touches other data, because
// it only changes numbers whose highest byte is 00 or FF.
//
// How many bytes of the instruction come before the distance? 0: it is not such an instruction.
constexpr Byte x86Opcode(Byte a, Byte b, Byte c) {
    const bool jump = (a & 0xFE) == 0xE8;                                                                // E8 and E9: call and jump
    const bool jumpIf = (a == 0x0F) & ((b & 0xF0) == 0x80);                                              // 0F 80 to 0F 8F: conditional jump
    const bool known = (b == 0x8B) | (b == 0x8D) | (b == 0x89) | (b == 0x3B) | (b == 0x03);              // mov, lea, mov, cmp, add
    const bool address = ((a & 0xF8) == 0x48) & known & ((c & 0xC7) == 0x05);                            // 48 to 4F: an instruction on data at an address
    return static_cast<Byte>(jump | jumpIf << 1 | address * 3);
}
inline void x86Filter(std::span<Byte> data, bool forward) {
    // First the result of x86Opcode for 64 places in a row. This simple loop without `if` lets the compiler
    // work on many bytes at once. Then we only visit the places where the result is not zero.
    constexpr size_t block = 64;
    std::array<Byte, block> found;
    const size_t end = data.size() < 7 ? 0 : data.size() - 6;  // the instruction and the number have to fit
    size_t next = 0;  // places before this one are done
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
                // The highest byte must always be 00 or FF, so we repeat bit 24 in it.
                if (jump >> 24 == 0x00 || jump >> 24 == 0xFF) store(&data[i], static_cast<std::uint32_t>(static_cast<std::int32_t>(changed) >> 7));
                next = i + 4;  // always, so that both directions hit the same places
            }
        }
    }
}

// The same for 64-bit ARM programs. Every instruction there has 4 bytes. Two of them hold the distance to
// their target: BL (a call) counts it in instructions, ADRP (an address) in pages of 4096 bytes.
inline void arm64Filter(std::span<Byte> data, bool forward) {
    for (size_t i = 0; i + 4 <= data.size(); i += 4) {
        const auto code = load<std::uint32_t>(&data[i]);
        if (code >> 26 == 0b100101) {  // BL: the distance is in the low 26 bits
            const auto there = static_cast<std::uint32_t>(i / 4);
            store(&data[i], (code & 0xFC000000) | ((forward ? code + there : code - there) & 0x03FFFFFF));
        } else if ((code & 0x9F000000) == 0x90000000) {  // ADRP: 2 low bits of the distance are in bits 29-30, 19 high ones in bits 5-23
            const auto page = static_cast<std::uint32_t>(i / 4096);
            const std::uint32_t distance = (code >> 29 & 3) | (code >> 5 & 0x7FFFF) << 2, changed = forward ? distance + page : distance - page;
            store(&data[i], (code & 0x9F00001F) | (changed & 3) << 29 | (changed >> 2 & 0x7FFFF) << 5);
        }
    }
}

// The unit byte filter. Subtracts the chosen byte of every unit from the two bytes next to it. When these
// bytes change together, small numbers are left. Works for units of 3 and 4 bytes (with 4, one byte
// stays unchanged). It helps with RGB pixels, for example.
inline void unitByteFilter(std::span<Byte> data, size_t unit, size_t chosen, bool forward) {
    for (size_t i = 0; i + unit <= data.size(); i += unit)
        for (const size_t other : {(chosen + 1) % unit, (chosen + unit - 1) % unit}) data[i + other] += static_cast<Byte>(forward ? -data[i + chosen] : data[i + chosen]);
}

// Subtracts from every byte the one `distance` bytes back. The second stage of the UnitByteStep filter.
inline void stepFilter(std::span<Byte> data, size_t distance, bool forward) {
    if (forward) for (size_t i = data.size(); i-- > distance;) data[i] -= data[i - distance];
    else for (size_t i = distance; i < data.size(); ++i) data[i] += data[i - distance];
}

// The prediction filter. The data is 16-bit numbers. It guesses that a number changes the same way as last time:
// number = 2 * previous - the one before, and keeps only the error. `step` is an even distance
// in bytes to the previous number of the same sequence, because sequences may be interleaved.
// It helps with sound, for example: 2 for mono, 4 for stereo.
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

// The delta filter. For tables, sound and other data where the same layout repeats every `step`
// bytes. Replaces every byte with its difference to the byte `step` bytes back, and then puts all
// the first bytes of the records side by side, then all the second ones and so on.
//   records  10 5 | 11 5 | 12 6     differences  10 5 | 1 0 | 1 1     result  10 1 1  5 0 1
inline void deltaInverse(std::span<Byte> data, size_t step) {
    const Bytes in(data.begin(), data.end());
    size_t from = 0;
    for (size_t column = 0; column < step; ++column) {
        Byte value = 0;
        for (size_t i = column; i < data.size(); i += step) data[i] = value = static_cast<Byte>(value + in[from++]);
    }
}

// Runs job(0), job(1), ... job(count-1), sharing them among threads.
inline void inParallel(size_t count, unsigned threads, auto&& job) {
    if (threads == 0) threads = std::max(1u, std::thread::hardware_concurrency());
    std::atomic<size_t> next = 0;
    auto work = [&] { for (size_t i; (i = next++) < count;) job(i); };
    std::vector<std::thread> helpers;
    for (size_t i = 1; i < std::min<size_t>(threads, count); ++i) helpers.emplace_back(work);
    work();
    for (auto& helper : helpers) helper.join();
}

// How many bytes of each chunk are restored? This way a thread that needs data from an earlier
// chunk knows whether it has to wait for another thread.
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

// Copies `bytes` bytes that lie `back` bytes before `target`. The copy may overlap itself.
// `room`: how many bytes from `target` on may be overwritten. If there is room, we always copy 16 bytes
// at a time, which is faster than minding the exact length; the next blocks overwrite the excess anyway.
inline void copyBack(Byte* target, size_t back, size_t bytes, size_t room) {
    const Byte* source = target - back;
    if (back >= 16 && bytes + 32 <= room) {
        std::memcpy(target, source, 16);  // most copies have up to 32 bytes, so this is usually all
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

// The same as the loop in DIFF, but 16 bytes at a time. Writes up to 15 bytes too many.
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

// The streams of one chunk after unpacking. Each is followed by huffman::spare zeros.
struct Streams {
    std::array<Bytes, Fresh + freshKinds> bytes;
    std::vector<std::uint16_t> distance2;  // distances put together from separate streams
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

// Restores the blocks of one chunk. `Fixed` is the unit size known at compile time (faster code) or 0.
//
// In turns: read up to 64 blocks, then perform them. Why not one by one?
//   - Knowing dozens of distances ahead, we can ask memory for the data we are about to copy.
//     Otherwise the processor would wait for it at almost every copy.
//   - The processor guesses which way an `if` goes, and a wrong guess costs as much as a dozen operations.
//     The kind of the next block cannot be guessed. So we always read the same way: new units (there may be
//     none), then a copy, and choose values without `if`.
template <size_t Fixed>
bool decodeBlocks(const Streams& streams, std::span<Byte> out, const ChunkSettings& c, size_t before, auto&& needEarlier, auto&& ready) {
    const size_t unit = Fixed ? Fixed : c.unit;
    const size_t end = out.size() - out.size() % unit;

    // Where we are in the streams. They end together with the chunk, which we check after every group of blocks:
    // within a group we can at most run into the zeros that follow a stream.
    const Byte *tags = streams.at(Tags), *tagsAfterData = streams.at(TagsAfterData), *extra = streams.at(Extra), *near = streams.at(Distance1);
    const Byte *const endTags = tags + streams.size(Tags), *const endAfterData = tagsAfterData + streams.size(TagsAfterData), *const endExtra = extra + streams.size(Extra), *const endNear = near + streams.size(Distance1);
    const std::uint16_t *middle = streams.distance2.data(), *const endMiddle = middle + streams.size(Distance2);
    const std::uint32_t *far = streams.distance4.data(), *const endFar = far + streams.size(Distance4);
    View differences(streams.at(Differences), streams.size(Differences));
    std::array<const Byte*, freshKinds> fresh, endFresh;
    for (size_t k = 0; k < freshKinds; ++k) fresh[k] = streams.at(Fresh + k), endFresh[k] = fresh[k] + streams.size(Fresh + k);

    // What to do: take `data` new bytes, then copy `length` bytes that lie `back` bytes earlier.
    struct Step {
        size_t data, length, back;
        bool diff;  // add differences to the copied bytes
    };
    constexpr size_t group = huffman::spare;
    std::array<Step, group> steps;
    size_t planned = 0;  // how many bytes the blocks read so far cover
    size_t lastDistance = 1, secondDistance = 1;  // the last and the second to last distance of COPY
    bool afterData = false;  // the previous group ended with DATA

    auto readStep = [&](Step& step) {
        size_t tag = afterData ? *tagsAfterData++ : *tags++;
        const bool isData = tag < 64;
        const size_t data = isData ? (tag + 1) * unit : 0;
        step = {data, 0, 0, false};
        if (data > end - planned) return false;
        planned += data;
        afterData = false;
        const size_t next = *tagsAfterData;
        if (isData && (next < 64 || planned == end)) {  // rare: a second DATA or the end of the chunk
            afterData = true;
            return true;
        }
        tagsAfterData += isData;
        tag = isData ? next : tag;

        const size_t kind = tag >> 5;  // 2: COPY2, 3: DIFF, 4-7: COPY with kk from 0 to 3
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

            // Chosen from a table and not with `?:`, because some compilers would turn that into an `if`.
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

    size_t to = 0;  // this many bytes are finished
    auto takeFresh = [&](size_t bytes) {
        Byte* target = out.data() + to;
        if (!c.splitFresh) {
            if (bytes > static_cast<size_t>(endFresh[0] - fresh[0])) return false;
            // We always copy 16 bytes, because a fixed number is faster, and the next blocks overwrite the excess.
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
        if (step.back > to) {  // reaches into an earlier chunk, so we may have to wait
            needEarlier(step.back - to, step.back > to + step.length ? step.back - to - step.length : 0);
            copyBack(target, step.back, step.length, step.length);  // exact, because another thread may still be writing further on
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
        if (to - announced >= 1 << 14) ready(announced = to);  // not too often, because it takes time
    }

    // Everything has to be used up.
    return takeFresh(out.size() - end) && tags == endTags && tagsAfterData == endAfterData && extra == endExtra && near == endNear && middle == endMiddle && far == endFar
        && differences.empty() && fresh == endFresh;
}

// For common units the compiler makes separate, faster code: calls job.operator()<Fixed>().
inline auto withUnit(size_t unit, auto&& job) {
    switch (unit) {
    case 1: return job.template operator()<1>();
    case 2: return job.template operator()<2>();
    case 3: return job.template operator()<3>();
    case 4: return job.template operator()<4>();
    default: return job.template operator()<0>();
    }
}

// Restores the data of one chunk, before the filter is undone. Returns false if the content makes no sense.
//   before             how many bytes of the chain lie in memory right before `out`
//   needEarlier(a, b)  waits for the bytes of the chain that lie a to b bytes before `out`
//   ready(n)           announces that n bytes of `out` are finished
inline bool decodeChunk(View in, std::span<Byte> out, const ChunkSettings& c, size_t before, auto&& needEarlier, auto&& ready) {
    if (in.size() == out.size()) {
        std::ranges::copy(in, out.begin());
        return true;
    }
    // A thread reuses the same memory for its next chunks. Allocating it anew takes a lot of time.
    thread_local Streams streams;
    if (!streams.unpack(in, out.size(), c.splitFresh)) return false;
    return withUnit(c.unit, [&]<size_t Fixed>() { return decodeBlocks<Fixed>(streams, out, c, before, needEarlier, ready); });
}

// Parts: data made of blocks of the same kind, for example a texture (colors and pattern) or an array of numbers
// (high and low bytes). First come the first parts of all blocks, then all second parts, and so on.
//   phase = first + 16 * (size of a block - 1), blocks start at the byte `first`
//   step  = a bit for every byte of a block, lowest first: does a new part start here?
constexpr size_t partsBlock(const ChunkSettings& c) { return c.phase / 16 + 1; }
constexpr size_t partsFirst(const ChunkSettings& c) { return c.phase % 16; }

inline void partsFilter(std::span<Byte> data, const ChunkSettings& c, bool forward) {
    const size_t block = partsBlock(c), blocks = (data.size() - std::min(data.size(), partsFirst(c))) / block;
    const std::span<Byte> body = data.subspan(std::min(data.size(), partsFirst(c)), blocks * block);
    const Bytes from(body.begin(), body.end());
    size_t place = 0;  // where the current part lies when all of them are together
    for (size_t start = 0, end; start < block; start = end) {
        for (end = start + 1; end < block && !(c.step >> end & 1);) ++end;
        const size_t length = end - start;
        // A length known to the compiler makes the loop many times faster.
        auto move = [&]<size_t Fixed>() {
            const size_t n = Fixed ? Fixed : length;
            for (size_t i = 0; i < blocks; ++i) {
                const size_t apart = i * block + start, together = place + i * n;
                if (forward) std::memcpy(body.data() + together, from.data() + apart, n);
                else std::memcpy(body.data() + apart, from.data() + together, n);
            }
        };
        switch (length) {
        case 1: move.template operator()<1>(); break;
        case 2: move.template operator()<2>(); break;
        case 4: move.template operator()<4>(); break;
        case 8: move.template operator()<8>(); break;
        default: move.template operator()<0>();
        }
        place += blocks * length;
    }
}

inline void undoFilter(std::span<Byte> data, const ChunkSettings& c) {
    if (c.filter == Filter::X86) x86Filter(data, false);
    if (c.filter == Filter::Arm64) arm64Filter(data, false);
    if (c.filter == Filter::Delta) deltaInverse(data, c.step);
    if (c.filter == Filter::UnitByteStep) stepFilter(data, c.step * c.unit, false);
    if (c.filter == Filter::UnitByte || c.filter == Filter::UnitByteStep) unitByteFilter(data, c.unit, c.phase, false);
    if (c.filter == Filter::Predict16) predict16Filter(data, c.step, c.phase, false);
    if (c.filter == Filter::Parts) partsFilter(data, c, false);
}

// What does the file hold? Stored in the header right after "qoc".
enum Content : Byte { Plain = 0, Folder = 1, Encrypted = 2 };

// A file encrypted with a password has a header of its own. Its description and the encryption are in qoc_crypt.hpp.
constexpr size_t encryptedHeaderSize = 36;
constexpr std::uint64_t encryptedSize(std::uint64_t inside) {  // `inside`: the size of the file inside
    return encryptedHeaderSize + inside + 16 * ((inside >> 20) + (inside % (1 << 20) != 0));
}
inline bool isEncrypted(View in) {
    return in.size() >= encryptedHeaderSize && std::equal(magic.begin(), magic.end(), in.begin()) && in[magic.size()] == Encrypted;
}

// Does the data start like an unencrypted QOC file: the characters "qoc" and a known kind?
inline bool hasHeader(View in) {
    return in.size() >= headerSize && std::equal(magic.begin(), magic.end(), in.begin()) && in[magic.size()] <= Folder;
}

// Is this a whole QOC file or only its beginning? Files of other kinds count as whole.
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
        if (chunk == 0 && !reader.failed) return true;  // damaged, not cut off: open() reports the error
        done += chunk;
    }
    return !reader.failed;
}

// An open QOC file: the header and a list of its chunks, still packed.
struct File {
    struct Chunk {
        std::uint64_t start;  // where it starts in the data
        size_t size;          // how much data it holds
        std::uint32_t sum;
        ChunkSettings settings;
        View content;
    };
    bool archive = false;  // the data is a folder, see qoc_archive.hpp
    std::uint64_t size = 0;  // after unpacking
    std::vector<Chunk> chunks;
};

inline std::expected<File, std::string_view> open(View in) {
    if (in.size() < headerSize || !std::equal(magic.begin(), magic.end(), in.begin())) return std::unexpected("this is not a QOC file");
    if (in[magic.size()] == Encrypted) return std::unexpected("the file is encrypted with a password");
    if (!hasHeader(in)) return std::unexpected("the file was made by another version of QOC or is damaged (kind)");

    Reader reader(in.subspan(magic.size()));
    File file;
    const size_t content = reader.byte();
    if (content > Folder) return std::unexpected("this is not a QOC file");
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
        const bool phaseOk = unitByte ? (c.unit == 3 || c.unit == 4) && c.phase < c.unit : c.filter == Filter::Predict16 ? c.phase < 2 && c.step % 2 == 0 : c.filter == Filter::Parts || c.phase == 0;
        if (chunkSize == 0 || chunkSize > maxChunk || c.unit == 0 || filter > 7 || flags > 3 || !phaseOk || (c.linked && file.chunks.empty()) || c.step == 0) return std::unexpected("the file is damaged (chunk header)");
        file.chunks.push_back({start, chunkSize, sum, c, reader.take(bytes)});
        start += chunkSize;
    }
    if (reader.failed) return std::unexpected("the file is cut off");
    if (start != file.size) return std::unexpected("the file is cut off or damaged (size of the data)");
    return file;
}

// The number of the chunk with this place, that is the last one that starts at or before it.
inline size_t chunkAt(const File& file, std::uint64_t place) {
    return static_cast<size_t>(std::ranges::upper_bound(file.chunks, place, {}, &File::Chunk::start) - file.chunks.begin()) - 1;
}

// The first chunk needed to unpack chunk number i: a linked chunk needs the earlier ones.
inline size_t chainStart(const File& file, size_t i) {
    while (file.chunks[i].settings.linked) --i;
    return i;
}

// Unpacks `length` bytes of data starting at `begin`. Only touches the chunks that hold them
// and earlier ones of the same chain.
inline std::expected<Bytes, std::string_view> decodeRange(const File& file, std::uint64_t begin, std::uint64_t length, unsigned threads = 0) {
    if (begin > file.size || length > file.size - begin) return std::unexpected("the file is damaged (a place outside the data)");
    if (length == 0) return Bytes{};
    const size_t first = chainStart(file, chunkAt(file, begin)), last = chunkAt(file, begin + length - 1);
    const std::uint64_t start = file.chunks[first].start;

    Bytes out(file.chunks[last].start + file.chunks[last].size - start);
    std::atomic<bool> ok = true;
    const size_t count = last - first + 1;
    auto pieceOf = [&](size_t i) { return std::span(out).subspan(file.chunks[first + i].start - start, file.chunks[first + i].size); };

    // First all chunks without undoing filters, because later ones may copy from them. inParallel starts them
    // in order, so the one we wait for is always already running or finished.
    Progress progress(count);
    inParallel(count, threads, [&](size_t i) {
        const File::Chunk& chunk = file.chunks[first + i];
        const size_t chain = chainStart(file, first + i) - first;
        const auto needEarlier = [&](size_t farther, size_t nearer) {
            const std::uint64_t from = chunk.start - farther, to = chunk.start - nearer;
            for (size_t k = i; k-- > chain;) {
                const File::Chunk& earlier = file.chunks[first + k];
                if (earlier.start < to) progress.waitFor(k, static_cast<size_t>(std::min<std::uint64_t>(to - earlier.start, earlier.size)));
                if (earlier.start <= from) break;
            }
        };
        // Without a filter we compute the sum right away, while the data is still in the processor's fast memory.
        Checksum sum;
        const auto ready = [&](size_t n) {
            progress.set(i, n);
            if (chunk.settings.filter == Filter::None) sum.add(pieceOf(i).first(n));
        };
        const auto before = static_cast<size_t>(chunk.start - file.chunks[first + chain].start);
        if (!decodeChunk(chunk.content, pieceOf(i), chunk.settings, before, needEarlier, ready)) ok = false;
        progress.set(i, chunk.size);  // also after an error, so that nobody waits forever
        if (chunk.settings.filter == Filter::None && sum.finish(pieceOf(i)) != chunk.sum) ok = false;
    });
    inParallel(count, threads, [&](size_t i) {
        const File::Chunk& chunk = file.chunks[first + i];
        if (!ok || chunk.settings.filter == Filter::None) return;
        undoFilter(pieceOf(i), chunk.settings);
        if (checksum(pieceOf(i)) != chunk.sum) ok = false;
    });
    if (!ok) return std::unexpected("the file is damaged (the checksum does not match)");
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
