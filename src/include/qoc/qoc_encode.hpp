// QOC: packing. The format and unpacking are in qoc.hpp.
//
// The way of the data:
//   splitIntoChunks  cuts the data where its kind changes
//   chooseSettings   chooses the unit, filter and step of a chunk by packing a small sample
//   planGreedy       fast and high modes: takes the most profitable block at each position
//   planBest         max and ultra modes: looks for the cheapest sequence of blocks
//   BlockWriter      writes the chosen blocks
//   huffman::pack    makes the bytes shorter in the end

#pragma once
#include <cmath>
#include <functional>
#include <numeric>
#include <optional>
#include <ranges>
#include <span>
#include <utility>

#include <qoc/qoc.hpp>

namespace qoc {

constexpr size_t minChunk = 1u << 10;
constexpr size_t maxStep = 8192;  // the farthest step we look for (the file has room for 65535)

// How thoroughly to pack? Unpacking always works the same way.
enum class Level {
    Fast,  // the fastest
    High,  // looks for repeats in many places
    Max,   // chooses the cheapest sequence of blocks
    Ultra, // the same, but searches much more thoroughly; the slowest
};

// A larger chunk sees farther repeats, but leaves fewer chunks for the threads.
constexpr size_t defaultChunk(Level level) { return level == Level::Ultra ? 8u << 20 : 4u << 20; }

constexpr size_t border = 48;  // chunks start only every this many bytes, so as not to cut a unit or a block of a texture

// Several threads pack one chunk: each takes a segment of about `size` bytes and first gets to know `past` bytes before it.
// The result does not depend on the number of threads. Fast mode does not divide chunks, because it finds only the last
// repeat of every kind, and a short `past` would hide the distant ones.
struct SegmentSizes {
    size_t size, past;
};
constexpr SegmentSizes segmentSizes(Level level, size_t all) {
    if (level == Level::Fast) return {maxChunk, 0};
    if (level == Level::Ultra) {
        const size_t size = std::clamp<size_t>(all / 16, 1 << 20, 2 << 20);  // smaller for less data, so that all cores have work
        return {size, size};
    }
    return {1 << 20, 512 << 10};
}

struct Settings {
    size_t unit = 1;               // default unit: a chunk uses another one only if it clearly helps
    bool forceUnit = false;        // true: every chunk uses exactly `unit`
    std::optional<Filter> filter;  // empty: every chunk chooses its filter
    size_t chunk = 0;              // the largest size, 1 KB..64 MB, 0 = depends on the mode
    size_t block = maxBlock;       // how much data to pack together, at most maxBlock; less = less memory, also for unpacking
    std::vector<std::uint64_t> files;     // where the files of a folder start, see splitIntoFiles; empty = pack them together
    bool archive = false;          // the data is a folder, see qoc_archive.hpp
    Level level = Level::Fast;
    unsigned threads = 0;          // 0 = as many as the processor has
};

// Which kk will a COPY with this distance have? 1, 2, 3 are distances of 1, 2 or 4 bytes.
// The fourth byte is almost always 0, so it costs nothing in the end. That is why kk is also roughly the cost in bytes.
constexpr size_t distanceKind(size_t distance) { return distance <= 1u << 8 ? 1 : distance <= 1u << 16 ? 2 : 3; }

// How many units are needed to have at least this many bytes?
constexpr size_t unitsFor(size_t bytes, size_t unit) { return (bytes + unit - 1) / unit; }

// The delta filter in the packing direction. It is described at deltaInverse in qoc.hpp.
inline Bytes deltaForward(View in, size_t step) {
    Bytes out;
    out.reserve(in.size());
    for (size_t column = 0; column < step; ++column) {
        Byte previous = 0;
        for (size_t i = column; i < in.size(); i += step) {
            out.push_back(static_cast<Byte>(in[i] - previous));
            previous = in[i];
        }
    }
    return out;
}

// How many bytes at the beginning are the same? Compares 8 at a time.
inline size_t commonBytes(const Byte* a, const Byte* b, size_t limit) {
    size_t i = 0;
    for (; i + 8 <= limit; i += 8)
        if (const auto different = load<std::uint64_t>(a + i) ^ load<std::uint64_t>(b + i)) return i + std::countr_zero(different) / 8;
    while (i < limit && a[i] == b[i]) ++i;
    return i;
}

// The same, but backwards: how many bytes right before `a` and `b` are the same?
inline size_t commonBytesBefore(const Byte* a, const Byte* b, size_t limit) {
    size_t i = 0;
    for (; i + 8 <= limit; i += 8)
        if (const auto different = load<std::uint64_t>(a - i - 8) ^ load<std::uint64_t>(b - i - 8)) return i + static_cast<size_t>(std::countl_zero(different)) / 8;
    while (i < limit && a[-static_cast<std::ptrdiff_t>(i) - 1] == b[-static_cast<std::ptrdiff_t>(i) - 1]) ++i;
    return i;
}

// A table: where did the data last start the same way as at `pos`?
class LastPlaces {
public:
    // We compare the first `bytes` bytes, rounded up to whole units, but at most 8.
    LastPlaces(View in, size_t unit, size_t bytes, size_t size, std::uint32_t empty)
        : data_(in.data()), unit_(unit), skipped_(64 - 8 * std::min<size_t>(8, unitsFor(bytes, unit) * unit)),
          shift_(64 - std::countr_zero(size)), places_(size, empty) {}

    std::uint32_t& operator[](size_t pos) {
        const auto start = load<std::uint64_t>(data_ + pos * unit_) << skipped_;
        return places_[start * 0x9E3779B185EBCA87u >> shift_];
    }

private:
    const Byte* data_;
    size_t unit_, skipped_, shift_;
    std::vector<std::uint32_t> places_;
};

// Remembers where the data started the same way before.
//   fast mode:       one table that only holds the last such place.
//   high, max modes: three tables (by the first 3, 4 or 5, and 8 bytes), and `older_` leads
//                    from each place to older and older ones. The tables are larger in max.
class History {
public:
    // The first `past` units are data before the segment: we search in them, but not for them.
    History(View in, size_t unit, size_t past, Level level)
        : in_(in), unit_(unit), past_(past), ring_(level == Level::Fast ? 0 : level == Level::High ? 1 << 16 : 1 << 18), near_(in, unit, 3, ring_ ? 1 << 14 : 1 << 1, 0),
          far_(in, unit, level == Level::Fast && unit > 1 ? 2 * unit : level == Level::High ? 4 : 5, level == Level::Max ? 1 << 17 : 1 << 16, 0),
          distant_(in, unit, 8, ring_ ? 1 << 18 : 1 << 1, 0), older_(ring_) {
        if (ring_ == 0) for (size_t pos = 0; pos < past && pos * unit + 8 <= in.size(); ++pos) far_[pos] = static_cast<std::uint32_t>(pos);
    }

    // Calls visit(distance) for similar places as long as visit returns true.
    void search(size_t pos, auto&& visit) {
        pos += past_;
        if (pos * unit_ + 8 > in_.size()) return;
        const auto now = static_cast<std::uint32_t>(pos);
        auto tryPlace = [&](std::uint32_t old) {
            const size_t distance = now - old;
            return distance == 0 || distance > maxDistance || visit(distance);
        };

        if (older_.empty()) {  // fast mode
            auto& last = far_[pos];
            tryPlace(last);
            last = now;
            return;
        }

        for (; added_ < pos; ++added_) add(added_);
        std::uint32_t old = far_[pos];
        for (int i = 0; i < searchDepth; ++i) {
            if (!tryPlace(old)) return;
            const std::uint32_t next = older_[old & (ring_ - 1)];
            if (next >= old || now - next > ring_) break;  // there are no older ones
            old = next;
        }
        if (tryPlace(near_[pos])) tryPlace(distant_[pos]);
    }

private:
    static constexpr int searchDepth = 16;

    void add(size_t pos) {
        // The middle of a long repeat would only clutter the memory.
        const Byte* start = in_.data() + pos * unit_;
        if (pos > 0 && std::memcmp(start, start - unit_, 8) == 0) return;
        auto& last = far_[pos];
        older_[pos & (ring_ - 1)] = last;
        last = near_[pos] = distant_[pos] = static_cast<std::uint32_t>(pos);
    }

    View in_;
    size_t unit_, past_;
    size_t ring_;  // `older_` remembers this many last places
    LastPlaces near_, far_, distant_;
    std::vector<std::uint32_t> older_;
    size_t added_ = 0;
};

// A more thorough memory for ultra mode. Places where the data starts the same way form a tree
// in alphabetical order: "smaller" data to the left, "larger" to the right. On the way down we compare
// with places that are more and more similar, so we find a long copy in a few steps
// and not after looking at thousands of places.
//
// Every step goes to another place in memory, and the processor waits long for the data. So we search
// for several neighbouring places at once, one step each in turn: while one waits, others compute.
class Tree {
public:
    struct Match {
        std::uint32_t distance, bytes;  // how far back and how many bytes match
    };

    // The first `past` units are data before the chunk: we search in them, but not for them.
    Tree(View in, size_t unit, size_t past)
        : in_(in), unit_(unit), past_(past), recent_(in, unit, 3, 1 << 14, none), roots_(in, unit, 5, std::bit_ceil(std::clamp<size_t>(in.size() / unit, 1 << 10, 1 << 20)), none), children_(in.size() / unit, {none, none}) {
        for (size_t first = 0; first < past; first += together) searchTogether(first);
    }

    // Longer and longer copies for `pos`. Successive calls have to move forward.
    std::span<const Match> search(size_t pos) {
        pos += past_;
        // We skip the middle of a long copy: the same data is already in the tree at the place we copy from.
        if (pos >= first_ + together) searchTogether(std::max(first_ + together, pos - std::min(pos, beforeCopyEnd)));
        const Walk& walk = walks_[pos - first_];
        return {walk.matches.data(), walk.found};
    }

private:
    static constexpr std::uint32_t none = ~std::uint32_t{0};
    static constexpr size_t depth = 24;  // one search takes at most this many steps down
    static constexpr size_t together = 32, beforeCopyEnd = 4;
    static constexpr size_t compared = 64;  // this many units decide the order in the tree

    // A search for one place, interrupted after every step.
    struct Walk {
        const Byte* now;
        bool running;
        Walk* next;  // waits for the end of this search
        size_t pos, limit, longest, steps, found;
        std::uint32_t old;                   // the place to compare with in the next step
        std::array<std::uint32_t*, 2> link;  // the next place is attached here: [0] a larger one, [1] a smaller one
        std::array<size_t, 2> same;          // this many bytes certainly match in each of these branches
        std::array<Match, depth + 2> matches;  // one more, because we first write and then decide whether it counts
    };

    bool canSearch(size_t pos) const { return pos < children_.size() && pos * unit_ + 8 <= in_.size(); }
    void fetch(std::uint32_t place) const {
        if (place == none) return;
        prefetch(in_.data() + size_t{place} * unit_);
        prefetch(&children_[place]);
    }

    // Two searches in the same tree must not mix, so the later one waits until the earlier one is over.
    // The others go on, because they are in different trees.
    void searchTogether(size_t first) {
        first_ = first;
        std::array<Walk*, together> active;
        size_t count = 0;
        for (size_t i = 0; i < together; ++i) {
            const size_t pos = first + i;
            Walk& walk = walks_[i];
            walk.found = 0;
            walk.running = false;
            if (canSearch(pos + together)) {
                prefetch(&roots_[pos + together]);
                prefetch(&recent_[pos + together]);
            }
            if (!canSearch(pos) || (pos < past_ && pos % 2 != 0)) continue;  // half of the data before the segment is enough
            start(walk, pos);
            if (walk.old != none && walk.old >= first && walks_[walk.old - first].running) walks_[walk.old - first].next = &walk;
            else active[count++] = &walk;
        }
        while (count > 0)
            for (size_t i = 0; i < count;) {
                Walk& walk = *active[i];
                if (step(walk)) {
                    ++i;
                    continue;
                }
                walk.running = false;
                active[i] = walk.next ? walk.next : active[--count];
            }
    }

    // `pos` becomes the root, and the old root is the first place to compare with.
    void start(Walk& walk, size_t pos) {
        const auto place = static_cast<std::uint32_t>(pos);
        walk.now = in_.data() + pos * unit_;
        walk.pos = pos;
        walk.running = true;
        walk.next = nullptr;
        walk.limit = std::min(compared * unit_, in_.size() - pos * unit_);
        walk.steps = walk.longest = 0;
        walk.link = {&children_[pos][1], &children_[pos][0]};
        walk.same = {0, 0};
        walk.old = std::exchange(roots_[pos], place);
        fetch(walk.old);
        // A short copy: the last place with the same three bytes.
        if (const std::uint32_t old = std::exchange(recent_[pos], place); old != none) offer(walk, old, 0);
    }

    // Compares with the place `old` and remembers it if it gives the longest copy. Almost without `if`, because the
    // processor could not guess the answers.
    size_t offer(Walk& walk, std::uint32_t old, size_t same) {
        const Byte* then = in_.data() + size_t{old} * unit_;
        if (same + 16 <= walk.limit) {
            const std::uint64_t low = load<std::uint64_t>(then + same) ^ load<std::uint64_t>(walk.now + same);
            const std::uint64_t high = load<std::uint64_t>(then + same + 8) ^ load<std::uint64_t>(walk.now + same + 8);
            const std::uint64_t first = low ? low : high;
            const size_t skipped = low ? 0 : 8;
            same += skipped + static_cast<size_t>(std::countr_zero(first)) / 8;  // 64 zeros, that is 8 bytes, if there is no difference
            if (first == 0) [[unlikely]] same += commonBytes(then + same, walk.now + same, walk.limit - same);
        } else {
            same += commonBytes(then + same, walk.now + same, walk.limit - same);
        }
        size_t bytes = same;
        if (same == walk.limit && same > walk.longest) {  // the whole compared part matches, so look further
            const size_t end = std::min(maxCount * unit_, in_.size() - walk.pos * unit_);
            bytes += commonBytes(then + same, walk.now + same, end - same);
        }
        walk.matches[walk.found] = {static_cast<std::uint32_t>(walk.pos - old), static_cast<std::uint32_t>(bytes)};
        walk.found += same > walk.longest;
        walk.longest = std::max(walk.longest, same);
        return same;
    }

    // One step down the tree. Returns false when the search is over.
    bool step(Walk& walk) {
        if (walk.old == none || walk.steps++ == depth) {
            *walk.link[0] = *walk.link[1] = none;
            return false;
        }
        const std::uint32_t old = walk.old;
        const size_t same = offer(walk, old, std::min(walk.same[0], walk.same[1]));
        auto& child = children_[old];
        if (same >= walk.limit) {  // identical: the new place replaces the old one
            *walk.link[1] = child[0];
            *walk.link[0] = child[1];
            return false;
        }
        // Without `if`, because the processor could not guess which way we go.
        const bool smaller = in_[old * unit_ + same] < walk.now[same];
        *walk.link[smaller] = old;
        walk.link[smaller] = &child[smaller];
        walk.same[smaller] = same;
        walk.old = child[smaller];
        fetch(walk.old);
        return true;
    }

    View in_;
    size_t unit_, past_;
    LastPlaces recent_, roots_;  // three and five equal bytes
    std::vector<std::array<std::uint32_t, 2>> children_;
    std::array<Walk, together> walks_;
    size_t first_ = ~size_t{0} - together + 1;  // walks_ are for the places from `first_` on; none at the start
};

// A long repeat from far away: the bytes from `start` to `end` are the same as `distance` bytes earlier.
struct FarCopy {
    size_t start, end, distance;
    bool waits = false;  // unpacking would have to wait long for another thread
};

// Looks for long repeats in the whole chain of chunks, very quickly. It remembers only some places, chosen not by
// position but by content: where the hash of the next 8 bytes starts with `sparse` zeros in binary. Two equal
// copies therefore have the same places remembered, wherever they lie.
// We skip near repeats, because the more thorough History and Tree find them.
// Every chunk has a list of its own. When it is ready, we call ready(k), and another thread may start packing
// this chunk while the search still goes on. `ends` tells where the chunks end in `in`.
//
// Unpacking: threads restore several chunks at once, each a little behind the previous one. A copy from the end
// of an earlier chunk to the start of the next one means waiting until the former is almost finished. So we mark
// copies that would mean waiting for more than a quarter of a chunk, and prefer an older place to them.
inline void findFar(View in, std::span<const size_t> ends, std::span<std::vector<FarCopy>> found, int sparse, auto&& ready) {
    constexpr size_t nearby = 1 << 16, shortest = 16;
    const size_t places = std::bit_ceil(std::clamp<size_t>(in.size() >> (sparse + 1), 1 << 10, 1 << 22));
    constexpr std::uint32_t none = ~std::uint32_t{0};
    // For every hash: the last place, and the last place in an earlier chunk.
    struct Places { std::uint32_t last = none, earlier = none; };
    std::vector<Places> table(places);
    size_t chunk = 0;    // the first chunk whose list is not ready
    size_t current = 0;  // the chunk that holds `pos`
    size_t done = 0;     // we have a copy up to this place

    auto startOf = [&](size_t k) { return k == 0 ? 0 : ends[k - 1]; };
    // Does a copy from `old` to `pos` in a chunk that starts at `here` mean a long wait?
    auto waits = [&](size_t old, size_t pos, size_t here) {
        if (old >= here) return false;
        const size_t source = startOf(static_cast<size_t>(std::ranges::upper_bound(ends, old) - ends.begin()));
        return 4 * (pos - old) < 3 * (here - source);
    };

    // First we choose places in a piece of data and ask memory for their table entries, and only then
    // use them. This way we hardly wait.
    struct Sample { std::uint32_t pos, slot; };
    constexpr size_t block = 2048;
    std::array<Sample, block> samples;
    const size_t end = in.size() < 8 ? 0 : in.size() - 7;
    for (size_t start = 0; start < end; start += block) {
        while (ends[chunk] <= start) ready(chunk++);
        size_t count = 0;
        for (size_t pos = start; pos < std::min(start + block, end); ++pos) {
            const std::uint64_t hash = load<std::uint64_t>(&in[pos]) * 0x9E3779B185EBCA87u;
            samples[count] = {static_cast<std::uint32_t>(pos), static_cast<std::uint32_t>(hash >> 32 & (places - 1))};
            count += hash >> (64 - sparse) == 0;
        }
        for (size_t i = 0; i < count; ++i) prefetch(&table[samples[i].slot]);
        for (size_t i = 0; i < count; ++i) {
            const size_t pos = samples[i].pos;
            while (ends[current] <= pos) ++current;
            const size_t here = startOf(current);
            Places& known = table[samples[i].slot];
            std::uint32_t old = std::exchange(known.last, samples[i].pos);
            if (old != none && old < here) known.earlier = old;
            if (pos < done || old == none) continue;
            if (known.earlier != none && waits(old, pos, here) && !waits(known.earlier, pos, here)) old = known.earlier;
            if (pos - old <= nearby) continue;
            const size_t before = commonBytesBefore(&in[old], &in[pos], std::min<size_t>(old, pos - done));
            const size_t after = commonBytes(&in[old], &in[pos], in.size() - pos);
            if (before + after < shortest) continue;
            done = pos + after;
            // A repeat may stick out of the chunk; then it goes to several lists.
            for (size_t k = chunk; k < ends.size(); ++k) {
                const size_t from = std::max(startOf(k), pos - before);
                if (ends[k] > from) found[k].push_back({from, done, pos - old, waits(from - (pos - old), from, startOf(k))});
                if (ends[k] >= done) break;
            }
        }
    }
    while (chunk < ends.size()) ready(chunk++);
}

// The data one thread packs: a chunk or a piece of it. And what it knows about earlier data of the chain.
struct Segment {
    View data;
    size_t before = 0;  // how many bytes of the chain lie before it
    std::span<const FarCopy> distant;
    size_t past = 0;  // how many of those bytes to search thoroughly as well
    bool continues = false;  // the segment is not the first one of its chunk

    View withPast() const { return {data.data() - past, data.size() + past}; }

    // How many units from `pos` on does a distant repeat cover? `pos` may only grow. The distance is in units too.
    size_t farCount(size_t pos, size_t unit, size_t& distance) {
        const size_t place = before + pos * unit;
        while (!distant.empty() && distant.front().end <= place) distant = distant.subspan(1);
        if (distant.empty() || distant.front().start > place || distant.front().distance % unit != 0) return 0;
        distance = distant.front().distance / unit;
        return std::min(distant.front().end - place, data.size() - pos * unit) / unit;
    }
};

// Does a unit differ only a little from the one `back` bytes earlier?
inline bool isSimilar(const Byte* now, size_t back, size_t unit) {
    size_t i = 0;
    while (i < unit && static_cast<Byte>(now[i] - (now - back)[i] + 8) < 16) ++i;
    return i == unit;
}

// Looks for a step for DIFF: how many units back is there usually something similar?
// In an image it is the pixel above, in a table the same field of the previous row.
inline size_t findStep(View in, size_t unit) {
    const size_t total = in.size() / unit, longest = std::min(maxStep, total / 4);
    if (longest < 2) return 1;
    auto hits = [&](size_t step, size_t tries) {  // at how many of `tries` places does it fit?
        size_t n = 0;
        for (size_t i = 0; i < tries; ++i) n += isSimilar(in.data() + (longest + (total - longest) / tries * i) * unit, step * unit, unit);
        return n;
    };
    // Almost constant data needs no step, and text and programs (unit 1) are rarely smooth.
    const size_t smooth = hits(1, 512);
    if (smooth > 460 || (unit == 1 && smooth < 256)) return 1;

    std::array<std::pair<size_t, size_t>, 16> best{};  // first all of them roughly, then the best 16 precisely
    for (size_t step = 2; step <= longest; ++step) {
        const std::pair found{hits(step, 128), step};
        if (found > best.back()) {
            best.back() = found;
            std::ranges::sort(best, std::greater{});
        }
    }
    for (auto& [n, step] : best) n = step ? hits(step, 2048) : 0;
    return std::max<size_t>(1, std::ranges::max(best).second);
}

// One block: its kind, how many units it covers and (for COPY and DIFF) how far back it reaches.
struct Block {
    Tag tag = Data;
    size_t count = 0, distance = 0;
};

// Roughly how many bytes will a stream take once it is made shorter? `counts` tells how often each byte occurs.
using Counts = std::array<std::uint32_t, 256>;
inline double packedSize(const Counts& counts) {
    const double all = std::accumulate(counts.begin(), counts.end(), 0.0);
    double bits = 0, table = 53;  // the byte map, code lengths and sizes, roughly
    for (const auto count : counts)
        if (count > 0) bits += count * std::log2(all / count), table += 1 + (count * 32 > all);
    return std::min(all, bits / 8 + table);
}

// The finished content of a chunk.
struct Packed {
    Bytes content;
    bool splitFresh = false;
};

// Writes the blocks of a segment one after another.
class BlockWriter {
public:
    // `splitGain`: how much of the chunk 16 streams have to save for us to use them.
    // `continues`: earlier segments of the same chunk are written by other writers, see add.
    BlockWriter() = default;
    BlockWriter(View in, size_t unit, bool continues, double splitGain = 0) : in_(in), unit_(unit), continues_(continues), splitGain_(splitGain) {
        to(Tags).reserve(in.size() / 2);
        if (continues) lastDistance_ = secondDistance_ = unknown;
    }

    size_t position() const { return pos_; }
    size_t lastDistance() const { return lastDistance_; }  // the distance of the previous COPY
    size_t secondDistance() const { return secondDistance_; }  // and the different one before it
    size_t pendingData() const { return pos_ - dataStart_; }  // units waiting for a DATA block
    const std::array<Bytes, partCount>& parts() const { return parts_; }
    const Bytes& neighbours() const { return neighbours_; }  // for every byte of Fresh: the same byte of the previous unit

    void skip(size_t count) { pos_ += count; }  // a DATA will write these units

    void write(const Block& block) {
        writeData();
        if (block.tag == Copy && block.distance != lastDistance_ && block.distance == secondDistance_) {
            putCount(Copy2, block.count, 31);
            std::swap(lastDistance_, secondDistance_);
        } else if (block.tag == Copy) {
            const size_t kk = block.distance == lastDistance_ ? 0 : distanceKind(block.distance);
            const size_t d = block.distance - 1;
            putCount(Copy | kk << 5, block.count, 31);
            for (size_t i = 0; i < distanceBytes[kk]; ++i) put(to(distancePart(kk, i)), d >> (8 * i) & 255, 1);
            if (kk > 0) secondDistance_ = std::exchange(lastDistance_, block.distance);
        }
        if (block.tag == Diff) {
            putCount(Diff | (block.distance != 1) << 4, block.count, 15);
            const Byte* now = in_.data() + pos_ * unit_;
            const Byte* old = now - block.distance * unit_;
            const size_t bytes = block.count * unit_;
            auto difference = [&](size_t i) { return i < bytes ? static_cast<Byte>(now[i] - old[i] + 8) : 0; };
            for (size_t i = 0; i < bytes; i += 2) put(to(Differences), difference(i) | difference(i + 1) << 4, 1);
        }
        pos_ += block.count;
        dataStart_ = pos_;
    }

    // Call after the last block.
    void close() {
        writeData();
        putFresh(pos_ * unit_, in_.size() - pos_ * unit_);  // the rest, if the unit does not divide the chunk
    }

    // Adds the blocks of the next segment of the same chunk. Both have to be closed.
    void add(const BlockWriter& next) {
        for (size_t p = 0; p < partCount; ++p) {
            View from = next.parts_[p];
            if (p == Tags && afterData_ && !from.empty()) {  // the first block of `next` turns out to stand after a DATA
                put(to(TagsAfterData), from[0], 1);
                from = from.subspan(1);
            }
            append(parts_[p], from);
        }
        append(neighbours_, next.neighbours_);
        afterData_ = next.afterData_;
    }

    // Call after `close`.
    Packed finish() const {
        Packed packed;
        for (size_t p = 0; p < Fresh; ++p) huffman::pack(parts_[p], packed.content);

        // New units: one stream or 16? Count the bytes in successive pieces and choose the shorter way.
        // A portion of 16 streams covers a longer piece of data, so we count them every 8 ordinary portions.
        const Bytes& fresh = parts_[Fresh];
        double together = 0, split = 0;
        std::array<Counts, freshKinds> counts{};
        Counts all{};
        for (size_t i = 0; i < fresh.size(); ++i) {
            ++all[fresh[i]];
            ++counts[kindOf(neighbours_[i])][fresh[i]];
            const bool last = i + 1 == fresh.size();
            if (last || (i + 1) % huffman::portionSize == 0) together += packedSize(std::exchange(all, {}));
            if (last || (i + 1) % (8 * huffman::portionSize) == 0)
                for (Counts& kind : counts) split += packedSize(std::exchange(kind, {}));
        }
        packed.splitFresh = split + splitGain_ * (static_cast<double>(packed.content.size()) + together) < together;
        if (!packed.splitFresh) {
            huffman::pack(fresh, packed.content);
            return packed;
        }
        std::array<Bytes, freshKinds> kinds;
        for (size_t i = 0; i < fresh.size(); ++i) kinds[kindOf(neighbours_[i])].push_back(fresh[i]);
        for (const Bytes& kind : kinds) huffman::pack(kind, packed.content);
        return packed;
    }

private:
    Bytes& to(Part part) { return parts_[part]; }

    // The first byte of a block with the number of units. `field` is the largest number in the field: 31 or 15.
    void putCount(size_t tag, size_t count, size_t field) {
        put(to(afterData_ ? TagsAfterData : Tags), tag | std::min(count - 1, field), 1);
        afterData_ = false;
        if (count > field) put(to(Extra), count - field - 1, 1);
    }
    void putFresh(size_t start, size_t size) {
        append(to(Fresh), in_.subspan(start, size));
        const size_t missing = !continues_ && start < unit_ ? std::min(size, unit_ - start) : 0;  // the first unit has no neighbour
        neighbours_.resize(neighbours_.size() + missing, 0);
        if (size > missing) append(neighbours_, View(in_.data() + start + missing - unit_, size - missing));  // in a later segment this may start before it
    }
    void writeData() {
        while (dataStart_ < pos_) {
            const size_t n = std::min(pos_ - dataStart_, maxData);
            put(to(afterData_ ? TagsAfterData : Tags), Data | (n - 1), 1);
            afterData_ = true;
            putFresh(dataStart_ * unit_, n * unit_);
            dataStart_ += n;
        }
    }

    View in_;
    size_t unit_ = 1;
    bool continues_ = false;
    double splitGain_ = 0;
    std::array<Bytes, partCount> parts_;
    Bytes neighbours_;
    static constexpr std::uint32_t unknown = ~std::uint32_t{0};  // the decoder knows a distance here, but we do not
    size_t pos_ = 0, dataStart_ = 0, lastDistance_ = 1, secondDistance_ = 1;
    bool afterData_ = false;
};

// Fast and high modes: takes the block that saves the most bytes at each position.
template <size_t Fixed>
void planGreedy(Segment segment, size_t anyUnit, size_t diffStep, bool strong, BlockWriter& out) {
    const View in = segment.data;
    const size_t unit = Fixed ? Fixed : anyUnit, before = segment.before / unit;
    const size_t total = in.size() / unit;  // positions and lengths are in units
    const Byte* data = in.data();
    History history(segment.withPast(), unit, segment.past / unit, strong ? Level::High : Level::Fast);

    constexpr size_t goodEnough = 64;  // with a copy of this many bytes we do not look for a longer one

    // How many units in a row from `pos` on are the same as `distance` earlier?
    auto countEqual = [&](size_t pos, size_t distance, size_t limit) {
        const Byte* now = data + pos * unit;
        return commonBytes(now - distance * unit, now, std::min(limit, total - pos) * unit) / unit;
    };
    // How many units in a row from `pos` on differ only a little from those `step` units back?
    auto countSimilar = [&](size_t pos, size_t step) {
        size_t n = 0;
        while (n < maxDiffCount && pos + n < total && isSimilar(data + (pos + n) * unit, step * unit, unit)
               && countEqual(pos + n, 1, 2) < 2) ++n;  // leave repeats to COPY
        return n;
    };
    // The best block at `pos` and how many bytes it saves. `insideData`: does it interrupt a DATA?
    auto findBlock = [&](size_t pos, bool insideData) {
        Block best;
        std::ptrdiff_t bestSaved = 0;
        auto offer = [&](Tag tag, size_t count, size_t cost, size_t distance = 0) {
            // An interrupted DATA has to start again afterwards, and that costs a byte.
            const auto saved = static_cast<std::ptrdiff_t>(count * unit) - static_cast<std::ptrdiff_t>(cost + insideData);
            if (count > 0 && saved > bestSaved) best = {tag, count, distance}, bestSaved = saved;
        };
        if (pos > 0) {
            const size_t n = countEqual(pos, 1, maxCount);
            offer(Copy, n, 1 + (out.lastDistance() != 1 && out.secondDistance() != 1) + (n >= 32), 1);
            if (n >= 20) return std::pair(best, bestSaved);  // so good that we look no further
        }
        if (before + pos >= out.lastDistance()) {
            const size_t n = countEqual(pos, out.lastDistance(), maxCount);
            offer(Copy, n, 1 + (n >= 32), out.lastDistance());
            if (!strong && bestSaved >= 6) return std::pair(best, bestSaved);
        }
        if (before + pos >= out.secondDistance()) {
            const size_t n = countEqual(pos, out.secondDistance(), maxCount);
            offer(Copy, n, 1 + (n >= 32), out.secondDistance());
        }
        size_t farDistance = 0;
        if (const size_t n = std::min(segment.farCount(pos, unit, farDistance), maxCount); n > 0) {
            offer(Copy, n, 1 + distanceKind(farDistance) + (n >= 32), farDistance);
            if (n * unit >= goodEnough) return std::pair(best, bestSaved);
        }
        history.search(pos, [&](size_t distance) {
            // The next places are farther and farther away, so only a longer copy can win.
            // A quick test first: does the unit match by which it has to be longer?
            const size_t next = pos + best.count;
            if (next >= total) return false;
            const Byte* now = data + next * unit;
            if (*now != *(now - distance * unit)) return true;
            const size_t n = countEqual(pos, distance, maxCount);
            offer(Copy, n, 1 + distanceKind(distance) + (n >= 32), distance);
            return n < maxCount;  // whether to keep looking
        });
        for (const size_t step : {size_t{1}, diffStep}) {
            if (pos < step || bestSaved >= 6) break;
            const size_t n = countSimilar(pos, step);
            offer(Diff, n, 1 + (n >= 16) + (n * unit + 1) / 2, step);
            if (diffStep == 1) break;
        }
        return std::pair(best, bestSaved);
    };

    constexpr size_t longEnough = 32;  // with this many bytes we do not check whether it gets better further on
    while (out.position() < total) {
        auto [best, saved] = findBlock(out.position(), out.pendingData() > 0);
        // High mode looks one step ahead: maybe a better block starts one unit later?
        // This does not pay with large units, because the skipped one has to go to DATA,
        // or when we have a cheap copy with a remembered distance.
        const bool cheap = best.tag == Copy && (best.distance == out.lastDistance() || best.distance == out.secondDistance());
        if (strong && unit < 3 && !cheap && best.count > 0 && best.count * unit < longEnough && out.position() + 1 < total) {
            const auto [next, nextSaved] = findBlock(out.position() + 1, true);
            if (nextSaved > saved) {
                out.skip(1);
                best = next;
            }
        }
        if (best.count > 0) out.write(best);
        // When nothing matches for long, move in larger and larger steps.
        else out.skip(std::min({total - out.position(), 1 + (out.pendingData() * unit >> (strong ? 8 : 6)), size_t{16}}));
    }
}

// How many bits does it cost to write each byte in each stream? We count in 1/16 of a bit.
// It depends on how frequent the byte is.
// The counts are corrected as we go: learn() adds what was written since the last time.
class Costs {
public:
    std::array<std::array<std::uint32_t, 256>, Fresh + freshKinds> byte;
    std::array<std::uint32_t, 16> difference;  // one 4-bit difference

    Costs() {
        for (auto& part : byte) part.fill(8 * 16);
        difference.fill(4 * 16);
    }

    // From now on we learn from another BlockWriter. What we already know stays, but counts less, because
    // the new one chooses its blocks differently.
    void startAgain() {
        seen_ = {};
        for (auto& counts : counts_)
            for (float& count : counts) count *= 0.3f;
    }

    void learn(const BlockWriter& writer) {
        for (auto& counts : counts_) {
            // Old bytes count less and less, because the data may change.
            const float all = std::accumulate(counts.begin(), counts.end(), 0.0f);
            if (all > remembered) for (float& count : counts) count *= remembered / all;
        }
        for (size_t p = 0; p < partCount; ++p) {
            const Bytes& part = writer.parts()[p];
            for (size_t i = seen_[p]; i < part.size(); ++i) ++counts_[p < Fresh ? p : Fresh + kindOf(writer.neighbours()[i])][part[i]];
            seen_[p] = part.size();
        }

        for (size_t p = 0; p < byte.size(); ++p) setPrices(counts_[p], byte[p]);
        std::array<float, 16> nibbles{};
        for (size_t b = 0; b < 256; ++b) nibbles[b & 15] += counts_[Differences][b], nibbles[b >> 4] += counts_[Differences][b];
        setPrices(nibbles, difference);
    }

private:
    static constexpr float remembered = 15000;

    template <size_t N>
    static void setPrices(const std::array<float, N>& counts, std::array<std::uint32_t, N>& prices) {
        constexpr float never = 0.3f;  // a byte that has not occurred may still appear
        const float all = std::log2(std::accumulate(counts.begin(), counts.end(), never * N));
        for (size_t i = 0; i < N; ++i) prices[i] = static_cast<std::uint32_t>(16 * std::min(14.0f, all - std::log2(counts[i] + never)));
    }

    std::array<std::array<float, 256>, Fresh + freshKinds> counts_{};
    std::array<size_t, partCount> seen_{};
};

// Max and ultra modes: finds the cheapest sequence of blocks, like the shortest route on a map.
//   Positions in the data are cities, and every possible block is a road from `pos` to `pos + count`
//   whose length is its cost in bits. We go from the start and remember the cheapest known way
//   to reach each city. In the end we read the route backwards.
template <size_t Fixed>
void planBest(Segment segment, size_t anyUnit, size_t diffStep, Costs& costs, bool useDiff, bool thorough, std::uint32_t average, BlockWriter& out) {
    const View in = segment.data;
    const size_t unit = Fixed ? Fixed : anyUnit, before = segment.before / unit;
    const size_t total = in.size() / unit;
    const Byte* data = in.data();
    // Ultra mode searches with a tree: it finds almost everything, but takes long. Tables are enough for max mode.
    std::optional<Tree> tree;
    std::optional<History> history;
    if (thorough) tree.emplace(segment.withPast(), unit, segment.past / unit);
    else history.emplace(segment.withPast(), unit, segment.past / unit, Level::Max);

    // We also skip a position that is only this much more expensive than the next one: at most 2 bits and no more than one unit costs.
    const std::uint32_t closeEnough = thorough ? 0 : std::min<std::uint32_t>(2 * 16, average);

    // The cost of the first byte of a block (and `extra`) for every number of units, separately after DATA.
    using TagCosts = std::array<std::array<std::uint32_t, maxCount + 1>, 7>;  // 0-3: COPY by kk, 4: COPY2, 5-6: DIFF
    std::array<TagCosts, 2> allTagCosts{};
    auto fillTagCosts = [&] {
        for (size_t after = 0; after < 2; ++after)
            for (size_t kind = 0; kind < 7; ++kind)
                for (size_t n = 1, field = kind < 5 ? 31 : 15; n <= field + 256; ++n) {
                    const size_t tag = kind < 4 ? Copy | kind << 5 : kind == 4 ? size_t{Copy2} : Diff | (kind - 5) << 4;
                    allTagCosts[after][kind][n] = costs.byte[after ? TagsAfterData : Tags][tag | std::min(n - 1, field)] + (n > field ? costs.byte[Extra][n - field - 1] : 0);
                }
    };
    fillTagCosts();

    struct Place {
        std::uint32_t price, lastDistance, secondDistance, distance;  // the cheapest way here and the last block on it
        std::uint16_t count;
        Tag tag;
        Byte dataCount;  // how many units the open DATA already has
    };
    constexpr size_t window = 1 << 14;  // this many positions are computed at once
    constexpr size_t longEnough = 64;   // we do not try to shorten a copy this long
    constexpr std::uint32_t unreached = ~std::uint32_t{0};
    constexpr std::uint32_t startPrice = 1000;  // not 0, because a longer DATA may be cheaper, and an unsigned price must not fall below zero
    std::vector<Place> places;
    std::array<std::vector<std::uint32_t>, 2> similar, differenceCost;  // for step 1 and `diffStep`
    std::vector<Block> route;

    while (out.position() < total) {
        const size_t start = out.position(), size = std::min(total - start, window);
        places.assign(size + 1, {unreached, 0, 0, 0, 0, Data, 0});
        places[0] = {startPrice, static_cast<std::uint32_t>(out.lastDistance()), static_cast<std::uint32_t>(out.secondDistance()), 0, 0, Data, static_cast<Byte>(out.pendingData() % maxData)};

        // From each position: how many units in a row suit DIFF, and what do their differences cost.
        const size_t steps[] = {1, diffStep}, diffKinds = !useDiff ? 0 : diffStep > 1 ? 2 : 1;
        for (size_t k = 0; k < diffKinds; ++k) {
            similar[k].assign(size + 1, 0);
            differenceCost[k].assign(size + 1, 0);
            for (size_t i = size; i-- > 0;) {
                differenceCost[k][i] = differenceCost[k][i + 1];
                const Byte* now = data + (start + i) * unit;
                if (start + i < steps[k] || !isSimilar(now, steps[k] * unit, unit)) continue;
                similar[k][i] = similar[k][i + 1] + 1;
                for (size_t b = 0; b < unit; ++b) differenceCost[k][i] += costs.difference[static_cast<Byte>(now[b] - (now - steps[k] * unit)[b] + 8)];
            }
        }

        for (size_t i = 0; i < size; ++i) {
            const Place here = places[i];
            if (here.price == unreached) continue;
            // If the next position can be reached just as cheaply, it is not worth leaving from here.
            if (i + 1 < size && places[i + 1].price <= here.price + closeEnough) continue;
            const TagCosts& tagCost = allTagCosts[here.dataCount > 0];
            const size_t pos = start + i, limit = std::min(maxCount, size - i);
            auto countEqual = [&](size_t distance) {
                const Byte* now = data + pos * unit;
                return commonBytes(now - distance * unit, now, limit * unit) / unit;
            };
            auto arrive = [&](size_t count, std::uint32_t price, Tag tag, size_t distance, size_t lastDistance, size_t dataCount = 0) {
                if (price < places[i + count].price)
                    places[i + count] = {price, static_cast<std::uint32_t>(lastDistance), lastDistance == here.lastDistance ? here.secondDistance : here.lastDistance,
                                         static_cast<std::uint32_t>(distance),
                                         static_cast<std::uint16_t>(count), tag, static_cast<Byte>(dataCount)};
            };
            size_t longest = 0;
            // A block can also be shortened, so we try every length from `least` to `n`.
            auto arriveAll = [&](size_t least, size_t n, size_t kind, std::uint32_t price, Tag tag, size_t distance, size_t lastDistance) {
                if (n >= longEnough) least = n;
                for (size_t count = least; count <= n; ++count) arrive(count, price + tagCost[kind][count], tag, distance, lastDistance);
                longest = std::max(longest, n);
            };

            // A DATA with n+1 units replaces a DATA with n, so we only pay the difference.
            std::uint32_t price = here.price + costs.byte[Tags][Data | here.dataCount] - (here.dataCount == 0 ? 0 : costs.byte[Tags][Data | (here.dataCount - 1)]);
            for (size_t b = 0; b < unit; ++b) price += costs.byte[Fresh + kindOf(pos > 0 ? data[(pos - 1) * unit + b] : 0)][data[pos * unit + b]];
            arrive(1, price, Data, 0, here.lastDistance, (here.dataCount + 1) % maxData);

            if (before + pos >= here.lastDistance) arriveAll(1, countEqual(here.lastDistance), 0, here.price, Copy, here.lastDistance, here.lastDistance);

            if (before + pos >= here.secondDistance && here.secondDistance != here.lastDistance) arriveAll(1, countEqual(here.secondDistance), 4, here.price, Copy, here.secondDistance, here.secondDistance);
            if (pos > 0 && here.lastDistance != 1 && here.secondDistance != 1) arriveAll(1, countEqual(1), 1, here.price + costs.byte[Distance1][0], Copy, 1, 1);

            // The cost of the distance in a COPY, without the first byte.
            auto distancePrice = [&](size_t distance, size_t bytes) {
                std::uint32_t sum = 0;
                for (size_t b = 0; b < distanceBytes[bytes]; ++b) sum += costs.byte[distancePart(bytes, b)][(distance - 1) >> (8 * b) & 255];
                return sum;
            };
            size_t farDistance = 0;
            if (const size_t n = std::min(segment.farCount(pos, unit, farDistance), limit); n > longest) {
                const size_t bytes = distanceKind(farDistance);
                arriveAll(1, n, bytes, here.price + distancePrice(farDistance, bytes), Copy, farDistance, farDistance);
            }

            if (longest < longEnough) {
                std::array<size_t, 4> reached;  // how long a copy we already have with distances of kind 1, 2, 3
                reached.fill(unitsFor(3, unit) - 1);
                auto offer = [&](size_t distance, size_t n) {
                    const size_t bytes = distanceKind(distance);
                    if (distance > maxDistance || n <= reached[bytes]) return;
                    arriveAll(reached[bytes] + 1, n, bytes, here.price + distancePrice(distance, bytes), Copy, distance, distance);
                    for (size_t k = bytes; k < 4; ++k) reached[k] = std::max(reached[k], n);
                };
                if (tree) {
                    for (const auto [distance, bytes] : tree->search(pos)) offer(distance, std::min(bytes / unit, limit));
                } else {
                    history->search(pos, [&](size_t distance) {
                        // A quick test first: does the unit match by which the copy has to be longer?
                        const size_t next = reached[distanceKind(distance)];
                        if (next >= limit) return false;
                        const Byte* now = data + (pos + next) * unit;
                        if (*now == *(now - distance * unit)) offer(distance, countEqual(distance));
                        return longest < longEnough;  // whether to keep looking
                    });
                }
            }
            for (size_t k = 0; k < diffKinds; ++k) {
                const size_t n = std::min({size_t{similar[k][i]}, maxDiffCount, limit});
                for (size_t count = 1; count <= n; count = count < 32 || count == n ? count + 1 : n)
                    arrive(count, here.price + tagCost[5 + k][count] + differenceCost[k][i] - differenceCost[k][i + count] + (count * unit % 2 ? costs.difference[0] : 0), Diff, steps[k], here.lastDistance);
            }
            if (longest >= longEnough) i += longest - 1;  // we take a long copy as a whole right away
        }

        route.clear();
        for (size_t i = size; i > 0; i -= places[i].count) route.push_back({places[i].tag, places[i].count, places[i].distance});
        for (const Block& block : std::views::reverse(route)) {
            if (block.tag == Data) out.skip(block.count);
            else out.write(block);
        }
        costs.learn(out);
        fillTagCosts();
    }
}

// The data of a chunk after the filter. Without a filter it is the same data, and `room` stays empty.
inline View filterChunk(View in, const ChunkSettings& c, Bytes& room) {
    if (c.filter == Filter::None) return in;
    if (c.filter == Filter::Delta) {
        room = deltaForward(in, c.step);
    } else {
        room = Bytes(in.begin(), in.end());
        if (c.filter == Filter::X86) x86Filter(room, true);
        if (c.filter == Filter::Arm64) arm64Filter(room, true);
        if (c.filter == Filter::UnitByte || c.filter == Filter::UnitByteStep) unitByteFilter(room, c.unit, c.phase, true);
        if (c.filter == Filter::UnitByteStep) stepFilter(room, c.step * c.unit, true);
        if (c.filter == Filter::Predict16) predict16Filter(room, c.step, c.phase, true);
        if (c.filter == Filter::Parts) partsFilter(room, c, true);
    }
    return room;
}

// Packs one segment of filtered data. `Fixed` is the unit size known at compile time (faster code) or 0.
template <size_t Fixed>
BlockWriter packSegment(const Segment& segment, const Settings& s, const ChunkSettings& c) {
    const View in = segment.data;
    const bool usedStep = c.filter == Filter::Delta || c.filter == Filter::UnitByteStep || c.filter == Filter::Predict16 || c.filter == Filter::Parts;
    const size_t diffStep = usedStep ? 1 : c.step;  // these filters have already used the step

    const bool route = s.level >= Level::Max;  // look for the cheapest route?
    // 16 streams unpack more slowly, so the faster modes only use them for a clear gain.
    BlockWriter greedy(in, c.unit, segment.continues, 0.02);
    planGreedy<Fixed>(segment, c.unit, diffStep, s.level == Level::High, greedy);
    greedy.close();
    if (!route) return greedy;

    // We learn the costs of bytes from a quick packing of the same data.
    Costs costs;
    costs.learn(greedy);
    costs.startAgain();
    BlockWriter best(in, c.unit, segment.continues);
    // DIFF takes long to compute, so we skip it if the quick packing hardly used it.
    const bool useDiff = greedy.parts()[Differences].size() * 200 > in.size();
    // How much does a unit cost on average, in 1/16 of a bit?
    const size_t quick = std::transform_reduce(greedy.parts().begin(), greedy.parts().end(), size_t{0}, std::plus{}, [](const Bytes& part) { return part.size(); });
    const auto average = static_cast<std::uint32_t>(16 * 8 * quick * c.unit / in.size());
    auto plan = [&](const Segment& part, BlockWriter& out) { planBest<Fixed>(part, c.unit, diffStep, costs, useDiff, s.level == Level::Ultra, average, out); };
    // The best blocks are different from the quick ones, so we first practice on the beginning, only to learn better costs.
    Segment beginning = segment;
    beginning.data = in.first(std::min(in.size() / 4, size_t{256} << 10));
    beginning.past = 0;
    BlockWriter practice(beginning.data, c.unit, segment.continues);
    plan(beginning, practice);
    costs.startAgain();
    plan(segment, best);
    best.close();
    return best;
}

// Packs data that has nothing to do with any earlier data.
inline Packed encodeBlocks(View in, const Settings& s, const ChunkSettings& c) {
    Bytes room;
    const Segment all{filterChunk(in, c, room), 0, {}};
    return withUnit(c.unit, [&]<size_t Fixed>() { return packSegment<Fixed>(all, s, c); }).finish();
}

// Which stride suits the delta filter? The one with the smallest average difference between bytes:
// 4 for 16-bit stereo music, the length of a record for tables.
inline size_t findStride(View sample) {
    size_t best = 1;
    std::uint64_t smallest = ~std::uint64_t{0};
    for (size_t stride = 1; stride <= 64 && 2 * stride < sample.size(); ++stride) {
        std::uint64_t sum = 0;
        for (size_t i = stride; i < sample.size(); ++i) {
            const auto difference = static_cast<Byte>(sample[i] - sample[i - stride]);
            sum += std::min<unsigned>(difference, 256u - difference);
        }
        if (sum + sum / 32 < smallest) {  // a multiple of the same stride gives almost the same
            smallest = sum;
            best = stride;
        }
    }
    return best;
}

// A sample of a piece of data: a few slices spread evenly from start to end.
inline Bytes takeSample(View in, size_t unit, size_t pieces, size_t piece) {
    const size_t align = std::lcm(border, unit);  // a slice starts at the beginning of a unit, for every unit we try
    Bytes sample;
    if (in.size() <= pieces * piece) {
        append(sample, in);
    } else {
        for (size_t i = 0; i < pieces; ++i) {
            const size_t start = (in.size() - piece) / (pieces - 1) * i;
            append(sample, in.subspan(start / align * align, piece / align * align));
        }
    }
    return sample;
}
inline Bytes smallSample(View in, size_t unit) { return takeSample(in, unit, 4, 8 << 10); }
inline Bytes largeSample(View in, size_t unit, Level level) { return takeSample(in, unit, 8, level == Level::Fast ? 16 << 10 : 32 << 10); }

// Which ways of dividing into parts may suit the data? We count how short the bytes of each part would be on their own,
// and return only the ways clearly better than leaving the data as it is, usually none.
inline std::vector<ChunkSettings> findParts(View sample) {
    constexpr size_t most = 16;
    using Counts = std::array<std::uint32_t, 256>;
    std::array<Counts, most> byPlace{};
    for (size_t i = 0; i < sample.size(); ++i) ++byPlace[i % most][sample[i]];

    // The size in bits of bytes with these counts, together with a table of codes.
    auto bitsOf = [](const Counts& counts) {
        const auto all = static_cast<float>(std::accumulate(counts.begin(), counts.end(), 0u));
        float bits = 0;
        for (const std::uint32_t n : counts) if (n > 0) bits += static_cast<float>(n) * std::log2(all / static_cast<float>(n)) + 4;
        return bits;
    };
    auto add = [](Counts& to, const Counts& from) { for (size_t i = 0; i < 256; ++i) to[i] += from[i]; };
    Counts whole{};
    for (const Counts& counts : byPlace) add(whole, counts);

    struct Way {
        size_t block, starts;
    };
    constexpr Way ways[] = {{2, 0b11}, {4, 0b1111}, {8, 0b11111111},                    // numbers: every byte on its own
                            {8, 0b10001}, {8, 0b101}, {16, 0b1000100000101}, {16, 0b10100000101}};  // textures: BC1, BC4, BC3, BC5
    const float enough = bitsOf(whole) * 0.96f;
    std::vector<ChunkSettings> good;
    for (const auto [block, starts] : ways) {
        float smallest = enough;
        ChunkSettings best{1, Filter::Parts, starts};
        for (size_t first = 0; first < block; first += block > 4 ? 4 : block) {
            float bits = 0;
            for (size_t start = 0, end; start < block; start = end) {
                Counts part{};
                for (end = start; end == start || (end < block && !(starts >> end & 1)); ++end)
                    for (size_t place = first + end; place < first + most; place += block) add(part, byPlace[place % most]);
                bits += bitsOf(part);
            }
            if (bits < smallest) {
                smallest = bits;
                best.phase = first + 16 * (block - 1);
            }
        }
        if (smallest < enough) good.push_back(best);
    }
    return good;
}

// The chosen settings and the size of the large sample packed with them (0: not checked).
struct Choice {
    ChunkSettings settings;
    size_t sampleSize = 0;
};

// Chooses the settings by quickly packing a sample of the data in various ways. The small sample is
// the qualifying round. The best go on to a final on the large sample, but only if the result was close.
inline Choice chooseSettings(View in, Settings s) {
    const Level level = std::exchange(s.level, Level::Fast);
    const Bytes sample = smallSample(in, s.unit);
    struct Candidate {
        size_t size;
        ChunkSettings settings;
        bool preferred;
    };
    std::vector<Candidate> candidates;
    // A change has to bring a clear gain: about 3%, and the x86 filter about 11%. It breaks repeats between
    // similar programs, and a sample does not show that.
    auto margin = [](const ChunkSettings& c) { return c.filter == Filter::X86 ? 9u : 32u; };
    auto measure = [&](View data, const ChunkSettings& c, bool preferred) {
        const size_t size = encodeBlocks(data, s, c).content.size();
        return preferred ? size : size + size / margin(c);
    };
    auto attempt = [&](ChunkSettings c, bool preferred = true) { candidates.push_back({measure(sample, c, preferred), c, preferred}); };

    attempt({s.unit});
    if (!s.forceUnit)
        for (const size_t unit : {1, 2, 3, 4, 8})
            if (unit != s.unit) attempt({unit}, false);

    const size_t unit = std::ranges::min_element(candidates, {}, &Candidate::size)->settings.unit, step = findStep(in, unit);
    auto allowed = [&](Filter filter) { return s.filter ? *s.filter == filter : filter == Filter::None || filter == Filter::X86 || filter == Filter::Arm64 || !s.forceUnit; };
    if (!allowed(Filter::None)) candidates.clear();  // a forced filter: the attempts so far do not count
    const bool forced = s.filter.has_value();
    if (allowed(Filter::None) && step > 1) attempt({unit, Filter::None, step});
    if (allowed(Filter::X86)) attempt({unit, Filter::X86, 1}, forced);
    if (allowed(Filter::X86) && forced && step > 1) attempt({unit, Filter::X86, step});
    if (allowed(Filter::Arm64)) attempt({unit, Filter::Arm64, 1}, forced);
    if (allowed(Filter::Delta)) {
        attempt({1, Filter::Delta, findStride(sample)}, forced);
        if (step > 1 && step * unit < 65536) attempt({1, Filter::Delta, step * unit}, forced);
    }

    // If a unit of 3 or 4 is the best, try subtracting one of its bytes from its neighbours, each in turn,
    // and then also the unit one `step` back. We do not know what the data is, so the size of the sample decides.
    const bool fitsUnit = unit == 3 || unit == 4;
    if ((fitsUnit || forced) && (allowed(Filter::UnitByte) || allowed(Filter::UnitByteStep))) {
        const size_t size = fitsUnit ? unit : 3;
        std::vector<Candidate> tries;
        for (size_t chosen = 0; chosen < size; ++chosen) {
            const ChunkSettings c{size, Filter::UnitByte, fitsUnit ? step : 1, chosen};
            tries.push_back({measure(sample, c, forced), c, forced});
        }
        const Candidate best = *std::ranges::min_element(tries, {}, &Candidate::size);
        if (allowed(Filter::UnitByte)) candidates.push_back(best);
        if (allowed(Filter::UnitByteStep) && (step > 1 || forced)) attempt({size, Filter::UnitByteStep, step, best.settings.phase}, forced);
    }
    // If delta with an even stride helps, also try predicting 16-bit numbers.
    if (allowed(Filter::Predict16)) {
        const size_t stride = findStride(sample);
        if (forced || (std::ranges::min_element(candidates, {}, &Candidate::size)->settings.filter == Filter::Delta && stride % 2 == 0 && stride <= 16))
            for (const size_t phase : {0, 1})
                for (const size_t numbers : {2, 4}) attempt({numbers, Filter::Predict16, stride % 2 ? 2 : stride, phase}, forced);
    }

    if (allowed(Filter::Parts)) {
        for (const ChunkSettings& parts : findParts(sample)) attempt(parts, forced);
        if (candidates.empty()) attempt({1, Filter::Parts, 0b11, 16}, forced);  // forced, but no way suits the data: blocks of 2 bytes
    }

    std::ranges::stable_sort(candidates, {}, &Candidate::size);
    const size_t close = candidates[0].size + candidates[0].size / 8 + 100;
    size_t finalists = 1;
    while (finalists < std::min<size_t>(candidates.size(), 3) && candidates[finalists].size <= close) ++finalists;
    if (finalists == 1) return {candidates[0].settings};
    candidates.resize(finalists);
    const Bytes large = largeSample(in, s.unit, level);
    for (Candidate& c : candidates) c.size = measure(large, c.settings, c.preferred);
    const Candidate& best = *std::ranges::min_element(candidates, {}, &Candidate::size);
    return {best.settings, best.preferred ? best.size : best.size * margin(best.settings) / (margin(best.settings) + 1)};
}

// A piece of data that goes to one chunk.
struct Piece {
    size_t start = 0, size = 0;
    ChunkSettings settings;
    size_t sampleSize = 0;  // see Choice
};

// A sample does not show distant repeats, and a filter breaks them: it changes bytes, so they no longer match earlier ones.
// So a piece of which more than a quarter repeats from far away takes the settings of the place it repeats.
inline void keepRepeats(View in, std::span<Piece> pieces, const Settings& s) {
    const ChunkSettings plain{s.unit};
    auto changesBytes = [&](const Piece& piece) { return piece.settings.filter != Filter::None || piece.settings.unit != plain.unit; };
    if (std::ranges::none_of(pieces, changesBytes)) return;  // usually we stop here

    std::vector<size_t> ends;
    for (const Piece& piece : pieces) ends.push_back(piece.start + piece.size);
    std::vector<std::vector<FarCopy>> found(pieces.size());
    findFar(in, ends, found, 5, [](size_t) {});
    // Calls use(source, size) for the repeats of piece number i, with the number of the piece they come from.
    auto repeatsOf = [&](size_t i, auto&& use) {
        for (const FarCopy& copy : found[i]) {
            size_t from = std::max(copy.start, ends[i] - pieces[i].size) - copy.distance;
            const size_t to = std::min(copy.end, ends[i]) - copy.distance;
            for (auto k = static_cast<size_t>(std::ranges::upper_bound(ends, from) - ends.begin()); from < to; from = ends[k++]) use(k, std::min(to, ends[k]) - from);
        }
    };
    for (size_t i = 0; i < pieces.size(); ++i) {
        std::vector<size_t> repeated(i + 1);  // how much comes from each earlier piece
        repeatsOf(i, [&](size_t source, size_t size) { repeated[source] += size; });
        if (std::accumulate(repeated.begin(), repeated.end(), size_t{0}) <= pieces[i].size / 4) continue;
        const Piece& source = pieces[static_cast<size_t>(std::ranges::max_element(repeated) - repeated.begin())];
        if (source.settings == pieces[i].settings) continue;
        pieces[i].settings = source.settings;
        pieces[i].sampleSize = 0;
    }
    // Do many repeats still join pieces with different settings? Then both go back to the default ones.
    std::vector<size_t> lost(pieces.size());
    for (size_t i = 0; i < pieces.size(); ++i)
        repeatsOf(i, [&](size_t source, size_t size) {
            if (pieces[source].settings != pieces[i].settings) lost[source] += size, lost[i] += size;
        });
    for (size_t i = 0; i < pieces.size(); ++i)
        if (lost[i] > pieces[i].size / 4 && changesBytes(pieces[i])) pieces[i].settings = plain, pieces[i].sampleSize = 0;
}

// Divides the data into chunks. First it cuts the data into small pieces and chooses settings
// for each, and then joins a piece to the previous chunk if the settings of that chunk are
// almost as good for it. A new chunk does not see short repeats from before it, so it only
// pays with a clear gain.
inline std::vector<Piece> splitIntoChunks(View in, const Settings& s) {
    const size_t pieceSize = std::min<size_t>(s.chunk, s.level <= Level::High ? 2u << 20 : 1u << 20) / border * border;
    std::vector<Piece> pieces((in.size() + pieceSize - 1) / pieceSize);
    auto dataOf = [&](const Piece& piece) { return in.subspan(piece.start, piece.size); };

    inParallel(pieces.size(), s.threads, [&](size_t i) {
        pieces[i].start = i * pieceSize;
        pieces[i].size = std::min(pieceSize, in.size() - pieces[i].start);
        const Choice choice = chooseSettings(dataOf(pieces[i]), s);
        pieces[i].settings = choice.settings;
        pieces[i].sampleSize = choice.sampleSize;
    });
    if (s.level > Level::Fast && !s.filter && !s.forceUnit && !pieces.empty()) keepRepeats(in, pieces, s);

    Settings quick = s;
    quick.level = Level::Fast;
    auto fits = [&](const Piece& piece, const ChunkSettings& other) {
        if (piece.settings == other) return true;
        const Bytes sample = largeSample(dataOf(piece), s.unit, s.level);
        const size_t own = piece.sampleSize > 0 ? piece.sampleSize : encodeBlocks(sample, quick, piece.settings).content.size();
        return encodeBlocks(sample, quick, other).content.size() <= own + own / 16 + 100;
    };
    // Do the settings of the previous piece fit? Usually this answer is enough, and all threads compute it.
    std::vector<char> fitsPrevious(pieces.size());
    inParallel(pieces.size(), s.threads, [&](size_t i) { fitsPrevious[i] = i > 0 && fits(pieces[i], pieces[i - 1].settings); });

    std::vector<Piece> areas;  // areas with common settings
    for (size_t i = 0; i < pieces.size(); ++i) {
        const bool joins = i > 0 && (areas.back().settings == pieces[i - 1].settings ? fitsPrevious[i] : fits(pieces[i], areas.back().settings));
        if (joins) areas.back().size += pieces[i].size;
        else areas.push_back(pieces[i]);
    }

    // We divide an area that is too large into equal parts, so that the threads get the same amount of work.
    std::vector<Piece> chunks;
    for (const Piece& area : areas) {
        const size_t parts = area.size <= s.chunk ? 1 : (area.size - 1) / (s.chunk - border) + 1;
        for (size_t i = 0; i < parts; ++i) {
            const size_t from = area.size * i / parts / border * border;
            const size_t to = i + 1 == parts ? area.size : area.size * (i + 1) / parts / border * border;
            chunks.push_back({area.start + from, to - from, area.settings});
        }
    }
    return chunks;
}

// A chunk ready to be written, with its header. `in` is the data before the filter, `filtered` after it.
inline Bytes finishChunk(View in, View filtered, const ChunkSettings& c, bool linked, Packed packed) {
    if (packed.content.size() >= in.size()) packed = {Bytes(filtered.begin(), filtered.end())};
    Bytes out;
    out.reserve(chunkHeaderSize + packed.content.size());
    put(out, packed.content.size(), 4);
    put(out, in.size(), 4);
    put(out, checksum(in), 4);
    put(out, c.unit, 1);
    put(out, static_cast<size_t>(c.filter), 1);
    put(out, c.phase, 1);
    put(out, linked | packed.splitFresh << 1, 1);
    put(out, c.step, 2);
    append(out, packed.content);
    return out;
}

// Packs a chain of chunks that lie in `in` one after another and appends them to `out`.
//   Each chunk is packed by one thread. A chunk looks for near repeats only in itself, while findFar
//   finds the long and distant ones earlier, for the whole chain at once.
inline void encodeChain(View in, std::span<const Piece> pieces, const Settings& s, Bytes& out) {
    const size_t begin = pieces.front().start;
    const bool linked = pieces.size() > 1;

    // COPY works on filtered data, so the whole chain has to be in memory already filtered.
    Bytes room;
    if (linked) room.resize(pieces.back().start + pieces.back().size - begin);
    std::vector<View> data(pieces.size());
    std::vector<Bytes> rooms(pieces.size());
    inParallel(pieces.size(), s.threads, [&](size_t i) {
        data[i] = filterChunk(in.subspan(pieces[i].start, pieces[i].size), pieces[i].settings, rooms[i]);
        if (!linked) return;
        const auto place = std::span(room).subspan(pieces[i].start - begin, pieces[i].size);
        std::ranges::copy(data[i], place.begin());
        data[i] = place;
        rooms[i] = {};
    });

    // Several threads can pack one chunk: each takes a segment, and the last one puts them together.
    struct Job {
        size_t chunk, segment;
    };
    std::vector<Job> jobs;
    std::vector<std::vector<BlockWriter>> written(pieces.size());
    std::vector<std::atomic<size_t>> missing(pieces.size());
    const SegmentSizes sizes = segmentSizes(s.level, pieces.back().start + pieces.back().size - pieces.front().start);
    auto segmentStart = [&](size_t i, size_t k) { return pieces[i].size * k / written[i].size() / pieces[i].settings.unit * pieces[i].settings.unit; };
    for (size_t i = 0; i < pieces.size(); ++i) {
        const size_t count = (pieces[i].size - 1) / sizes.size + 1;
        for (size_t k = 0; k < count; ++k) jobs.push_back({i, k});
        written[i].resize(count);
        missing[i] = count;
    }

    // Job 0 looks for distant repeats, and the others pack one segment each as soon as the list of its chunk is ready.
    std::vector<std::vector<FarCopy>> distant(pieces.size());
    std::vector<size_t> ends;
    for (const Piece& piece : pieces) ends.push_back(piece.start + piece.size - begin);
    Progress listed(pieces.size());
    auto listReady = [&](size_t i) {
        // High and max modes do not use copies that would make threads wait for each other when unpacking,
        // unless the file would grow clearly without them. Ultra mode takes everything.
        if (s.level < Level::Ultra) {
            size_t waiting = 0;
            for (const FarCopy& copy : distant[i]) if (copy.waits) waiting += std::min(copy.end, ends[i]) - copy.start;
            if (waiting < pieces[i].size / 20) std::erase_if(distant[i], [](const FarCopy& copy) { return copy.waits; });
        }
        listed.set(i, 1);
    };
    std::vector<Bytes> chunks(pieces.size());
    const bool search = jobs.size() > 1;  // a segment does not see distant repeats by itself, even in the same chunk
    inParallel(jobs.size() + search, s.threads, [&](size_t job) {
        if (search && job == 0) return findFar(linked ? View(room) : data[0], ends, distant, s.level == Level::High ? 3 : 2, listReady);
        const auto [i, k] = jobs[job - search];
        if (search) listed.waitFor(i, 1);
        const ChunkSettings& c = pieces[i].settings;
        const size_t start = segmentStart(i, k), end = k + 1 == written[i].size() ? pieces[i].size : segmentStart(i, k + 1);
        // Without the data right before the segment, its start would not know short repeats. Only ultra mode
        // also uses the end of the previous chunk, because then threads that unpack have to wait for each other.
        const size_t before = pieces[i].start - begin + start, known = s.level == Level::Ultra && (before - start) % c.unit == 0 ? before : start;
        const Segment segment{data[i].subspan(start, end - start), before, distant[i], std::min(known, sizes.past) / c.unit * c.unit, k > 0};
        written[i][k] = withUnit(c.unit, [&]<size_t Fixed>() { return packSegment<Fixed>(segment, s, c); });
        if (--missing[i] > 0) return;

        BlockWriter& all = written[i][0];
        for (const BlockWriter& next : written[i] | std::views::drop(1)) all.add(next);
        chunks[i] = finishChunk(in.subspan(pieces[i].start, pieces[i].size), data[i], c, i > 0, all.finish());
        written[i].clear();
        written[i].shrink_to_fit();
    });
    for (const Bytes& chunk : chunks) append(out, chunk);
}

// Every file of a folder in chunks of its own (a chain). No chunk needs data from another file, so to get one
// file it is enough to unpack only its chunks.
inline std::vector<std::vector<Piece>> splitIntoFiles(View in, const Settings& s) {
    std::vector<std::vector<Piece>> chains(s.files.size());
    inParallel(chains.size(), s.threads, [&](size_t i) {
        const auto start = static_cast<size_t>(s.files[i]), size = static_cast<size_t>(i + 1 < s.files.size() ? s.files[i + 1] : in.size()) - start;
        const size_t parts = size == 0 ? 0 : (size - 1) / (s.chunk - border) + 1;
        for (size_t k = 0; k < parts; ++k) {
            const size_t from = start + size * k / parts / border * border;
            const size_t to = k + 1 == parts ? start + size : start + size * (k + 1) / parts / border * border;
            chains[i].push_back({from, to - from, chooseSettings(in.subspan(from, to - from), s).settings});
        }
    });
    return chains;
}

// Packs data that does not copy from any earlier data. `s.files` are places in this data.
inline Bytes encodeBlock(View in, const Settings& s) {
    std::vector<Bytes> packed;
    if (!s.files.empty()) {
        const auto chains = splitIntoFiles(in, s);
        packed.resize(chains.size());
        Settings one = s;
        one.threads = 1;
        inParallel(chains.size(), s.threads, [&](size_t i) {  // small files: every thread takes one
            if (chains[i].size() == 1) encodeChain(in, chains[i], one, packed[i]);
        });
        for (size_t i = 0; i < chains.size(); ++i)  // large files: all threads together
            if (chains[i].size() > 1) encodeChain(in, chains[i], s, packed[i]);
    } else if (const std::vector<Piece> pieces = splitIntoChunks(in, s); s.level == Level::Fast) {
        packed.resize(pieces.size());  // fast mode does not look for distant repeats, so there every chunk stands alone
        inParallel(pieces.size(), s.threads, [&](size_t i) { encodeChain(in, std::span(pieces).subspan(i, 1), s, packed[i]); });
    } else {
        encodeChain(in, pieces, s, packed.emplace_back());
    }
    Bytes out;
    out.reserve(std::transform_reduce(packed.begin(), packed.end(), size_t{0}, std::plus{}, [](const Bytes& part) { return part.size(); }));
    for (const Bytes& part : packed) append(out, part);
    return out;
}

// Packs data of any size block by block, so it does not have to fit in memory.
//   get(place, size)  returns a View of this part of the data, valid until the next call
//   write(view)       takes the next bytes of the result
inline void encode(std::uint64_t size, auto&& get, Settings s, auto&& write) {
    if (s.chunk == 0) s.chunk = defaultChunk(s.level);
    const std::uint64_t block = std::clamp<size_t>(s.block, s.chunk, maxBlock) / border * border;
    Bytes header(magic.begin(), magic.end());
    put(header, s.archive ? Folder : Plain, 1);
    put(header, size, 8);
    write(View(header));
    const std::vector<std::uint64_t> files = std::move(s.files);
    for (std::uint64_t start = 0; start < size; start += block) {
        const std::uint64_t end = std::min(size, start + block);
        s.files.clear();
        if (!files.empty()) {
            s.files.push_back(0);
            for (auto file = std::ranges::upper_bound(files, start); file != files.end() && *file < end; ++file) s.files.push_back(*file - start);
        }
        write(View(encodeBlock(get(start, static_cast<size_t>(end - start)), s)));
    }
}

inline Bytes encode(View in, const Settings& s) {
    Bytes out;
    encode(in.size(), [&](std::uint64_t place, size_t size) { return in.subspan(static_cast<size_t>(place), size); }, s, [&](View part) { append(out, part); });
    return out;
}

}  // namespace qoc
