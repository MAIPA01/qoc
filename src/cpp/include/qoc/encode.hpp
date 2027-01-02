/*
 * qoc - Quite OK Compression
 *
 * Licensed under the BSD 3-Clause License with Attribution Requirement.
 * See the LICENSE file for details: https://github.com/MAIPA01/qoc/blob/main/LICENSE
 *
 * Copyright (c) 2026, Patryk Antosik (MAIPA01)
 */

// QOC: packing. The format and unpacking are in decode.hpp.
//
// The way of the data:
//   split_into_chunks  cuts the data where its kind changes
//   choose_settings   chooses the unit, filter and step of a chunk by packing a small sample
//   plan_greedy       fast and high modes: takes the most profitable block at each position
//   plan_best         max and ultra modes: looks for the cheapest sequence of blocks
//   block_writer      writes the chosen blocks
//   huffman::pack    makes the bytes shorter in the end

#pragma once
#ifndef _QOC_ENCODE_HPP_
#define _QOC_ENCODE_HPP_

#include <qoc/bytes.hpp>
#include <qoc/decode.hpp>
#include <qoc/error.hpp>
#include <qoc/huffman.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <numeric>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace qoc {

	/**
	 * @defgroup qoc_encode encode
	 * @ingroup qoc
	 * @brief Packing data in memory (<qoc/encode.hpp>).
	 * @{
	 */

	/// @brief The smallest value of encode_settings::chunk, in bytes.
	inline constexpr std::size_t min_chunk = 1u << 10u;

	/// @brief How thoroughly to pack. Unpacking always works the same way.
	enum class pack_mode : std::uint8_t {
		Fast   = 0, ///< the fastest
		High   = 1, ///< looks for repeats in many places
		Max	   = 2, ///< chooses the cheapest sequence of blocks
		Ultra  = 3, ///< the same, but searches much more thoroughly; the slowest
		MinNum = Fast,
		MaxNum = Ultra,
	};

	/// @brief Name of the mode, "UNKNOWN" for a value that is not defined.
	[[nodiscard]] constexpr std::string_view to_string(const pack_mode mode) noexcept {
			switch (mode) {
			case pack_mode::Fast:  return "Fast";
			case pack_mode::High:  return "High";
			case pack_mode::Max:   return "Max";
			case pack_mode::Ultra: return "Ultra";
			}
		return "UNKNOWN";
	}

	/// @brief Settings of packing. The default ones suit any data.
	struct encode_settings {
		/// @brief How thoroughly to pack.
		pack_mode mode	 = pack_mode::Fast;
		/// @brief How many threads to use, 0 = as many as the processor has. The result does not depend on it.
		unsigned threads = 0;
		/// @brief The unit in bytes that chunks normally use, 1 to max_unit. A chunk uses another one only if it clearly helps.
		std::size_t unit = 1;
		/// @brief Every chunk uses exactly `unit`.
		bool force_unit	 = false;
		/// @brief A filter for every chunk; empty: every chunk chooses its own. Only None, X86, Arm64 and Delta can be forced.
		std::optional<filter_type> filter {}; // NOLINT(readability-redundant-member-init)
		/// @brief The largest chunk, min_chunk to max_chunk, 0 = depends on the mode.
		std::size_t chunk = 0;
		/// @brief How much data to pack together, min_block to max_block. A smaller block needs less memory, also for unpacking.
		std::size_t block = max_block;
	};

	/// @}

	namespace detail {

		inline constexpr size_t max_step = 8192; // the farthest step we look for (the file has room for 65535)

		// A larger chunk sees farther repeats, but leaves fewer chunks for the threads.
		constexpr size_t default_chunk(pack_mode mode) { return mode == pack_mode::Ultra ? 8u << 20u : 4u << 20u; }

		// What the data is. Only folders use it, see folder.hpp.
		struct data_layout {
			bool folder = false;
			// NOLINTNEXTLINE(readability-redundant-member-init)
			std::vector<std::uint64_t> files {}; // where the files start, see split_into_files; empty = pack them together
		};

		inline constexpr size_t border =
		  48; // chunks start only every this many bytes, so as not to cut a unit or a block of a texture

		// Several threads pack one chunk: each takes a segment of about `size` bytes and first gets to know `past` bytes before it.
		// The result does not depend on the number of threads. Fast mode does not divide chunks, because it finds only the last
		// repeat of every kind, and a short `past` would hide the distant ones.
		struct segment_layout {
			size_t size, past;
		};

		constexpr segment_layout segment_layout_for(pack_mode mode, size_t all) {
				if (mode == pack_mode::Fast) { return { max_chunk, 0 }; }
				if (mode == pack_mode::Ultra) {
					const size_t size =
					  std::clamp<size_t>(all / 16, 1u << 20u, 2u << 20u); // smaller for less data, so that all cores have work
					return { size, size };
				}
			return { 1u << 20u, 512u << 10u };
		}

		// Which kk will a COPY with this distance have? 1, 2, 3 are distances of 1, 2 or 4 bytes.
		// The fourth byte is almost always 0, so it costs nothing in the end. That is why kk is also roughly the cost in bytes.
		constexpr size_t distance_kind(size_t distance) { return distance <= 1u << 8u ? 1 : distance <= 1u << 16u ? 2 : 3; }

		// How many units are needed to have at least this many bytes?
		constexpr size_t units_for(size_t bytes, size_t unit) { return (bytes + unit - 1) / unit; }

		// The delta filter in the packing direction. It is described at delta_inverse in decode.hpp.
		inline buffer delta_forward(data_view in, size_t step) {
			buffer out;
			out.reserve(in.size());
				for (size_t column = 0; column < step; ++column) {
					byte_t previous = 0;
						for (size_t i = column; i < in.size(); i += step) {
							out.push_back(static_cast<byte_t>(in[i] - previous));
							previous = in[i];
						}
				}
			return out;
		}

		// How many bytes at the beginning are the same? Compares 8 at a time.
		inline size_t common_bytes(const byte_t* a, const byte_t* b, size_t limit) {
			size_t i = 0;
				for (; i + 8 <= limit; i += 8) {
						if (const auto different = load<std::uint64_t>(a + i) ^ load<std::uint64_t>(b + i)) {
							return i + std::countr_zero(different) / 8;
						}
				}
				while (i < limit && a[i] == b[i]) { ++i; }
			return i;
		}

		// The same, but backwards: how many bytes right before `a` and `b` are the same?
		inline size_t common_bytes_before(const byte_t* a, const byte_t* b, size_t limit) {
			size_t i = 0;
				for (; i + 8 <= limit; i += 8) {
						if (const auto different = load<std::uint64_t>(a - i - 8) ^ load<std::uint64_t>(b - i - 8)) {
							return i + static_cast<size_t>(std::countl_zero(different)) / 8;
						}
				}
				while (i < limit && a[-static_cast<std::ptrdiff_t>(i) - 1] == b[-static_cast<std::ptrdiff_t>(i) - 1]) { ++i; }
			return i;
		}

		// A table: where did the data last start the same way as at `pos`?
		class last_places {
		public:
			// We compare the first `bytes` bytes, rounded up to whole units, but at most 8.
			last_places(data_view in, size_t unit, size_t bytes, size_t size, std::uint32_t empty)
				: _data(in.data()), _unit(unit), _skipped(64 - 8 * std::min<size_t>(8, units_for(bytes, unit) * unit)),
				  _shift(64 - std::countr_zero(size)), _places(size, empty) {}

			std::uint32_t& operator[](size_t pos) {
				const auto start = load<std::uint64_t>(_data + pos * _unit) << _skipped;
				return _places[start * 0x9E37'79B1'85EB'CA87u >> _shift];
			}

		private:
			const byte_t* _data;
			size_t _unit, _skipped, _shift;
			std::vector<std::uint32_t> _places;
		};

		// Remembers where the data started the same way before.
		//   fast mode:       one table that only holds the last such place.
		//   high, max modes: three tables (by the first 3, 4 or 5, and 8 bytes), and `_older` leads
		//                    from each place to older and older ones. The tables are larger in max.
		class match_history {
		public:
			// The first `past` units are data before the segment: we search in them, but not for them.
			match_history(data_view in, size_t unit, size_t past, pack_mode mode)
				: _in(in), _unit(unit), _past(past), _ring(mode == pack_mode::Fast ? 0 :
														   mode == pack_mode::High ? 1u << 16u :
																					 1u << 18u),
				  _near(in, unit, 3, _ring != 0 ? 1u << 14u : 1u << 1u, 0), _far(in, unit,
																			  mode == pack_mode::Fast && unit > 1 ? 2 * unit :
																			  mode == pack_mode::High			  ? 4 :
																													5,
																			  mode == pack_mode::Max ? 1u << 17u : 1u << 16u, 0),
				  _distant(in, unit, 8, _ring != 0 ? 1u << 18u : 1u << 1u, 0), _older(_ring) {
					if (_ring == 0) {
							for (size_t pos = 0; pos < past && pos * unit + 8 <= in.size(); ++pos) {
								_far[pos] = static_cast<std::uint32_t>(pos);
							}
					}
			}

			// Calls visit(distance) for similar places as long as visit returns true.
			void search(size_t pos, auto&& visit) {
				pos += _past;
					if (pos * _unit + 8 > _in.size()) { return; }
				const auto now = static_cast<std::uint32_t>(pos);
				auto try_place = [&](std::uint32_t old) {
					const size_t distance = now - old;
					return distance == 0 || distance > max_distance || visit(distance);
				};

					if (_older.empty()) { // fast mode
						auto& last = _far[pos];
						try_place(last);
						last = now;
						return;
					}

					for (; _added < pos; ++_added) { _add(_added); }
				std::uint32_t old = _far[pos];
					for (int i = 0; i < search_depth; ++i) {
							if (!try_place(old)) { return; }
						const std::uint32_t next = _older[old & (_ring - 1)];
							if (next >= old || now - next > _ring) {
								break; // there are no older ones
							}
						old = next;
					}
					if (try_place(_near[pos])) { try_place(_distant[pos]); }
			}

		private:
			static constexpr int search_depth = 16;

			void _add(size_t pos) {
				// The middle of a long repeat would only clutter the memory.
				const byte_t* start = _in.data() + pos * _unit;
					if (pos > 0 && std::memcmp(start, start - _unit, 8) == 0) { return; }
				auto& last				  = _far[pos];
				_older[pos & (_ring - 1)] = last;
				last = _near[pos] = _distant[pos] = static_cast<std::uint32_t>(pos);
			}

			data_view _in;
			size_t _unit, _past;
			size_t _ring; // `_older` remembers this many last places
			last_places _near, _far, _distant;
			std::vector<std::uint32_t> _older;
			size_t _added = 0;
		};

		// A more thorough memory for ultra mode. Places where the data starts the same way form a tree
		// in alphabetical order: "smaller" data to the left, "larger" to the right. On the way down we compare
		// with places that are more and more similar, so we find a long copy in a few steps
		// and not after looking at thousands of places.
		//
		// Every step goes to another place in memory, and the processor waits long for the data. So we search
		// for several neighbouring places at once, one step each in turn: while one waits, others compute.
		class match_tree {
		public:
			struct match_t {
				std::uint32_t distance, bytes; // how far back and how many bytes match
			};

			// The first `past` units are data before the chunk: we search in them, but not for them.
			match_tree(data_view in, size_t unit, size_t past)
				: _in(in), _unit(unit), _past(past), _recent(in, unit, 3, 1u << 14u, none),
				  _roots(in, unit, 5, std::bit_ceil(std::clamp<size_t>(in.size() / unit, 1u << 10u, 1u << 20u)), none),
				  _children(in.size() / unit, { none, none }) {
					for (size_t first = 0; first < past; first += together) { _search_together(first); }
			}

			// Longer and longer copies for `pos`. Successive calls have to move forward.
			std::span<const match_t> search(size_t pos) {
				pos += _past;
					// We skip the middle of a long copy: the same data is already in the tree at the place we copy from.
					if (pos >= _first + together) {
						_search_together(std::max(_first + together, pos - std::min(pos, before_copy_end)));
					}
				const walk_t& walk = _walks[pos - _first];
				return { walk.matches.data(), walk.found };
			}

		private:
			static constexpr std::uint32_t none = ~std::uint32_t { 0 };
			static constexpr size_t depth		= 24; // one search takes at most this many steps down
			static constexpr size_t together = 32, before_copy_end = 4;
			static constexpr size_t compared = 64; // this many units decide the order in the tree

			// A search for one place, interrupted after every step.
			struct walk_t {
				const byte_t* now;
				bool running;
				walk_t* next; // waits for the end of this search
				size_t pos, limit, longest, steps, found;
				std::uint32_t old;						// the place to compare with in the next step
				std::array<std::uint32_t*, 2> link;		// the next place is attached here: [0] a larger one, [1] a smaller one
				std::array<size_t, 2> same;				// this many bytes certainly match in each of these branches
				std::array<match_t, depth + 2> matches; // one more, because we first write and then decide whether it counts
			};

			bool _can_search(size_t pos) const { return pos < _children.size() && pos * _unit + 8 <= _in.size(); }

			void _fetch(std::uint32_t place) const {
					if (place == none) { return; }
				prefetch(_in.data() + size_t { place } * _unit);
				prefetch(&_children[place]);
			}

			// Two searches in the same tree must not mix, so the later one waits until the earlier one is over.
			// The others go on, because they are in different trees.
			void _search_together(size_t first) {
				_first = first;
				std::array<walk_t*, together> active;
				size_t count = 0;
					for (size_t i = 0; i < together; ++i) {
						const size_t pos = first + i;
						walk_t& walk	 = _walks[i];
						walk.found		 = 0;
						walk.running	 = false;
							if (_can_search(pos + together)) {
								prefetch(&_roots[pos + together]);
								prefetch(&_recent[pos + together]);
							}
							if (!_can_search(pos) || (pos < _past && pos % 2 != 0)) {
								continue; // half of the data before the segment is enough
							}
						_start(walk, pos);
							if (walk.old != none && walk.old >= first && _walks[walk.old - first].running) {
								_walks[walk.old - first].next = &walk;
							}
							else { active[count++] = &walk; }
					}
					while (count > 0) {
							for (size_t i = 0; i < count;) {
								walk_t& walk = *active[i];
									if (_step(walk)) {
										++i;
										continue;
									}
								walk.running = false;
								active[i]	 = walk.next ? walk.next : active[--count];
							}
					}
			}

			// `pos` becomes the root, and the old root is the first place to compare with.
			void _start(walk_t& walk, size_t pos) {
				const auto place = static_cast<std::uint32_t>(pos);
				walk.now		 = _in.data() + pos * _unit;
				walk.pos		 = pos;
				walk.running	 = true;
				walk.next		 = nullptr;
				walk.limit		 = std::min(compared * _unit, _in.size() - pos * _unit);
				walk.steps = walk.longest = 0;
				walk.link				  = { &_children[pos][1], _children[pos].data() };
				walk.same				  = { 0, 0 };
				walk.old				  = std::exchange(_roots[pos], place);
				_fetch(walk.old);
					// A short copy: the last place with the same three bytes.
					if (const std::uint32_t old = std::exchange(_recent[pos], place); old != none) { _offer(walk, old, 0); }
			}

			// Compares with the place `old` and remembers it if it gives the longest copy. Almost without `if`, because the
			// processor could not guess the answers.
			size_t _offer(walk_t& walk, std::uint32_t old, size_t same) {
				const byte_t* then = _in.data() + size_t { old } * _unit;
					if (same + 16 <= walk.limit) {
						const std::uint64_t low = load<std::uint64_t>(then + same) ^ load<std::uint64_t>(walk.now + same);
						const std::uint64_t high =
						  load<std::uint64_t>(then + same + 8) ^ load<std::uint64_t>(walk.now + same + 8);
						const std::uint64_t first = low != 0 ? low : high;
						const size_t skipped	  = low != 0 ? 0 : 8;
						same += skipped + static_cast<size_t>(std::countr_zero(first)) /
											8; // 64 zeros, that is 8 bytes, if there is no difference
							if (first == 0) [[unlikely]] {
								same += common_bytes(then + same, walk.now + same, walk.limit - same);
							}
					}
					else { same += common_bytes(then + same, walk.now + same, walk.limit - same); }
				size_t bytes = same;
					if (same == walk.limit && same > walk.longest) { // the whole compared part matches, so look further
						const size_t end = std::min(max_count * _unit, _in.size() - walk.pos * _unit);
						bytes += common_bytes(then + same, walk.now + same, end - same);
					}
				walk.matches[walk.found] = { static_cast<std::uint32_t>(walk.pos - old), static_cast<std::uint32_t>(bytes) };
				walk.found += same > walk.longest ? 1 : 0;
				walk.longest = std::max(walk.longest, same);
				return same;
			}

			// One step down the tree. Returns false when the search is over.
			bool _step(walk_t& walk) {
					if (walk.old == none || walk.steps++ == depth) {
						*walk.link[0] = *walk.link[1] = none;
						return false;
					}
				const std::uint32_t old = walk.old;
				const size_t same		= _offer(walk, old, std::min(walk.same[0], walk.same[1]));
				auto& child				= _children[old];
					if (same >= walk.limit) { // identical: the new place replaces the old one
						*walk.link[1] = child[0];
						*walk.link[0] = child[1];
						return false;
					}
				// Without `if`, because the processor could not guess which way we go.
				const auto smaller	= static_cast<size_t>(_in[old * _unit + same] < walk.now[same]);
				*walk.link[smaller] = old;
				walk.link[smaller]	= &child[smaller];
				walk.same[smaller]	= same;
				walk.old			= child[smaller];
				_fetch(walk.old);
				return true;
			}

			data_view _in;
			size_t _unit, _past;
			last_places _recent, _roots; // three and five equal bytes
			std::vector<std::array<std::uint32_t, 2>> _children;
			std::array<walk_t, together> _walks;
			size_t _first = ~size_t { 0 } - together + 1; // _walks are for the places from `_first` on; none at the start
		};

		// A long repeat from far away: the bytes from `start` to `end` are the same as `distance` bytes earlier.
		struct far_copy {
			size_t start, end, distance;
			bool waits = false; // unpacking would have to wait long for another thread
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
		inline void find_far(data_view in, std::span<const size_t> ends, std::span<std::vector<far_copy>> found, unsigned sparse,
		  auto&& ready) {
			constexpr size_t nearby = 1u << 16u, shortest = 16;
			const size_t places			 = std::bit_ceil(std::clamp<size_t>(in.size() >> (sparse + 1u), 1u << 10u, 1u << 22u));
			constexpr std::uint32_t none = ~std::uint32_t { 0 };

			// For every hash: the last place, and the last place in an earlier chunk.
			struct places_t {
				std::uint32_t last, earlier;
			};

			std::vector<places_t> table(places, places_t { none, none });
			size_t chunk   = 0; // the first chunk whose list is not ready
			size_t current = 0; // the chunk that holds `pos`
			size_t done	   = 0; // we have a copy up to this place

			auto start_of  = [&](size_t k) { return k == 0 ? 0 : ends[k - 1]; };
			// Does a copy from `old` to `pos` in a chunk that starts at `here` mean a long wait?
			auto waits	   = [&](size_t old, size_t pos, size_t here) {
				if (old >= here) { return false; }
			const size_t source = start_of(static_cast<size_t>(std::ranges::upper_bound(ends, old) - ends.begin()));
			return 4 * (pos - old) < 3 * (here - source);
			};

			// First we choose places in a piece of data and ask memory for their table entries, and only then
			// use them. This way we hardly wait.
			struct sample_t {
				std::uint32_t pos, slot;
			};

			constexpr size_t block = 2048;
			std::array<sample_t, block> samples;
			const size_t end = in.size() < 8 ? 0 : in.size() - 7;
				for (size_t start = 0; start < end; start += block) {
						while (ends[chunk] <= start) { ready(chunk++); }
					size_t count = 0;
						for (size_t pos = start; pos < std::min(start + block, end); ++pos) {
							const std::uint64_t hash = load<std::uint64_t>(&in[pos]) * 0x9E37'79B1'85EB'CA87u;
							samples[count]			 = { static_cast<std::uint32_t>(pos),
								static_cast<std::uint32_t>(hash >> 32u & (places - 1)) };
							count += hash >> (64u - sparse) == 0 ? 1 : 0;
						}
						for (size_t i = 0; i < count; ++i) { prefetch(&table[samples[i].slot]); }
						for (size_t i = 0; i < count; ++i) {
							const size_t pos = samples[i].pos;
								while (ends[current] <= pos) { ++current; }
							const size_t here = start_of(current);
							places_t& known	  = table[samples[i].slot];
							std::uint32_t old = std::exchange(known.last, samples[i].pos);
								if (old != none && old < here) { known.earlier = old; }
								if (pos < done || old == none) { continue; }
								if (known.earlier != none && waits(old, pos, here) && !waits(known.earlier, pos, here)) {
									old = known.earlier;
								}
								if (pos - old <= nearby) { continue; }
							const size_t before = common_bytes_before(&in[old], &in[pos], std::min<size_t>(old, pos - done));
							const size_t after	= common_bytes(&in[old], &in[pos], in.size() - pos);
								if (before + after < shortest) { continue; }
							done = pos + after;
								// A repeat may stick out of the chunk; then it goes to several lists.
								for (size_t k = chunk; k < ends.size(); ++k) {
									const size_t from = std::max(start_of(k), pos - before);
										if (ends[k] > from) {
											found[k].push_back({ from, done, pos - old,
												waits(from - (pos - old), from, start_of(k)) });
										}
										if (ends[k] >= done) { break; }
								}
						}
				}
				while (chunk < ends.size()) { ready(chunk++); }
		}

		// The data one thread packs: a chunk or a piece of it. And what it knows about earlier data of the chain.
		struct chunk_segment {
			data_view data;
			size_t before = 0; // how many bytes of the chain lie before it
			std::span<const far_copy> distant;
			size_t past	   = 0;		// how many of those bytes to search thoroughly as well
			bool continues = false; // the segment is not the first one of its chunk

			data_view with_past() const { return { data.data() - past, data.size() + past }; }

			// How many units from `pos` on does a distant repeat cover? `pos` may only grow. The distance is in units too.
			size_t far_count(size_t pos, size_t unit, size_t& distance) {
				const size_t place = before + pos * unit;
					while (!distant.empty() && distant.front().end <= place) { distant = distant.subspan(1); }
					if (distant.empty() || distant.front().start > place || distant.front().distance % unit != 0) { return 0; }
				distance = distant.front().distance / unit;
				return std::min(distant.front().end - place, data.size() - pos * unit) / unit;
			}
		};

		// Does a unit differ only a little from the one `back` bytes earlier?
		inline bool is_similar(const byte_t* now, size_t back, size_t unit) {
			size_t i = 0;
				while (i < unit && static_cast<byte_t>(now[i] - (now - back)[i] + 8) < 16) { ++i; }
			return i == unit;
		}

		// Looks for a step for DIFF: how many units back is there usually something similar?
		// In an image it is the pixel above, in a table the same field of the previous row.
		inline size_t find_step(data_view in, size_t unit) {
			const size_t total = in.size() / unit, longest = std::min(max_step, total / 4);
				if (longest < 2) { return 1; }
			auto hits = [&](size_t step, size_t tries) { // at how many of `tries` places does it fit?
				size_t n = 0;
					for (size_t i = 0; i < tries; ++i) {
						n += is_similar(in.data() + (longest + (total - longest) / tries * i) * unit, step * unit, unit);
					}
				return n;
			};
			// Almost constant data needs no step, and text and programs (unit 1) are rarely smooth.
			const size_t smooth = hits(1, 512);
				if (smooth > 460 || (unit == 1 && smooth < 256)) { return 1; }

			std::array<std::pair<size_t, size_t>, 16> best {}; // first all of them roughly, then the best 16 precisely
				for (size_t step = 2; step <= longest; ++step) {
					const std::pair found { hits(step, 128), step };
						if (found > best.back()) {
							best.back() = found;
							std::ranges::sort(best, std::greater {});
						}
				}
				for (auto& [n, step] : best) { n = step != 0 ? hits(step, 2048) : 0; }
			return std::max<size_t>(1, std::ranges::max(best).second);
		}

		// One block: its kind, how many units it covers and (for COPY and DIFF) how far back it reaches.
		struct planned_block {
			tag_type tag = TagData;
			size_t count = 0, distance = 0;
		};

		// Roughly how many bytes will a stream take once it is made shorter? `counts` tells how often each byte occurs.
		using byte_counts = std::array<std::uint32_t, 256>;

		inline double packed_size(const byte_counts& counts) {
			const double all = std::accumulate(counts.begin(), counts.end(), 0.0);
			double bits = 0, table = 53; // the byte map, code lengths and sizes, roughly
				for (const auto count : counts) {
						if (count > 0) { bits += count * std::log2(all / count), table += count * 32 > all ? 2 : 1; }
				}
			return std::min(all, bits / 8 + table);
		}

		// The finished content of a chunk.
		struct packed_streams {
			buffer content;
			bool split_fresh = false;
		};

		// Writes the blocks of a segment one after another.
		class block_writer {
		public:
			// `split_gain`: how much of the chunk 16 streams have to save for us to use them.
			// `continues`: earlier segments of the same chunk are written by other writers, see add.
			block_writer() = default;

			block_writer(data_view in, size_t unit, bool continues, double split_gain = 0)
				: _in(in), _unit(unit), _continues(continues), _split_gain(split_gain) {
				_to(PartTags).reserve(in.size() / 2);
					if (continues) { _last_distance = _second_distance = unknown; }
			}

			size_t position() const { return _pos; }

			size_t last_distance() const { return _last_distance; } // the distance of the previous COPY

			size_t second_distance() const { return _second_distance; } // and the different one before it

			size_t pending_data() const { return _pos - _data_start; } // units waiting for a DATA block

			const std::array<buffer, PartCount>& parts() const { return _parts; }

			const buffer& neighbours() const {
				return _neighbours;
			} // for every byte of Fresh: the same byte of the previous unit

			void skip(size_t count) { _pos += count; } // a DATA will write these units

			void write(const planned_block& block) {
				_write_data();
					if (block.tag == TagCopy && block.distance != _last_distance && block.distance == _second_distance) {
						_put_count(TagCopy2, block.count, 31);
						std::swap(_last_distance, _second_distance);
					}
					else if (block.tag == TagCopy) {
						const size_t kk = block.distance == _last_distance ? 0 : distance_kind(block.distance);
						const size_t d	= block.distance - 1;
						_put_count(TagCopy | kk << 5u, block.count, 31);
							for (size_t i = 0; i < distance_bytes[kk]; ++i) {
								put(_to(distance_part(kk, i)), d >> (8 * i) & 255u, 1);
							}
							if (kk > 0) { _second_distance = std::exchange(_last_distance, block.distance); }
					}
					if (block.tag == TagDiff) {
						_put_count(TagDiff + (block.distance != 1 ? 16u : 0u), block.count, 15);
						const byte_t* now  = _in.data() + _pos * _unit;
						const byte_t* old  = now - block.distance * _unit;
						const size_t bytes = block.count * _unit;
						auto difference	   = [&](size_t i) -> unsigned {
							return i < bytes ? static_cast<byte_t>(now[i] - old[i] + 8) : 0;
						};
							for (size_t i = 0; i < bytes; i += 2) {
								put(_to(PartDifferences), difference(i) | difference(i + 1) << 4u, 1);
							}
					}
				_pos += block.count;
				_data_start = _pos;
			}

			// Call after the last block.
			void close() {
				_write_data();
				_put_fresh(_pos * _unit, _in.size() - _pos * _unit); // the rest, if the unit does not divide the chunk
			}

			// Adds the blocks of the next segment of the same chunk. Both have to be closed.
			void add(const block_writer& next) {
					for (size_t p = 0; p < PartCount; ++p) {
						data_view from = next._parts[p];
							if (p == PartTags && _after_data &&
								!from.empty()) { // the first block of `next` turns out to stand after a DATA
								put(_to(PartTagsAfterData), from[0], 1);
								from = from.subspan(1);
							}
						append(_parts[p], from);
					}
				append(_neighbours, next._neighbours);
				_after_data = next._after_data;
			}

			// Call after `close`.
			packed_streams finish() const {
				packed_streams packed;
					for (size_t p = 0; p < PartFresh; ++p) { huffman::pack(_parts[p], packed.content); }

				// New units: one stream or 16? Count the bytes in successive pieces and choose the shorter way.
				// A portion of 16 streams covers a longer piece of data, so we count them every 8 ordinary portions.
				const buffer& fresh = _parts[PartFresh];
				double together = 0, split = 0;
				std::array<byte_counts, fresh_kinds> counts {};
				byte_counts all {};
					for (size_t i = 0; i < fresh.size(); ++i) {
						++all[fresh[i]];
						++counts[kind_of(_neighbours[i])][fresh[i]];
						const bool last = i + 1 == fresh.size();
							if (last || (i + 1) % huffman::portion_size == 0) { together += packed_size(std::exchange(all, {})); }
							if (last || (i + 1) % (8 * huffman::portion_size) == 0) {
									for (byte_counts& kind : counts) { split += packed_size(std::exchange(kind, {})); }
							}
					}
				packed.split_fresh = split + _split_gain * (static_cast<double>(packed.content.size()) + together) < together;
					if (!packed.split_fresh) {
						huffman::pack(fresh, packed.content);
						return packed;
					}
				std::array<buffer, fresh_kinds> kinds;
					for (size_t i = 0; i < fresh.size(); ++i) { kinds[kind_of(_neighbours[i])].push_back(fresh[i]); }
					for (const buffer& kind : kinds) { huffman::pack(kind, packed.content); }
				return packed;
			}

		private:
			buffer& _to(stream_part part) { return _parts[part]; }

			// The first byte of a block with the number of units. `field` is the largest number in the field: 31 or 15.
			void _put_count(size_t tag, size_t count, size_t field) {
				put(_to(_after_data ? PartTagsAfterData : PartTags), tag | std::min(count - 1, field), 1);
				_after_data = false;
					if (count > field) { put(_to(PartExtra), count - field - 1, 1); }
			}

			void _put_fresh(size_t start, size_t size) {
				append(_to(PartFresh), _in.subspan(start, size));
				const size_t missing =
				  !_continues && start < _unit ? std::min(size, _unit - start) : 0; // the first unit has no neighbour
				_neighbours.resize(_neighbours.size() + missing, 0);
					if (size > missing) {
						append(_neighbours, data_view(_in.data() + start + missing - _unit,
											  size - missing)); // in a later segment this may start before it
					}
			}

			void _write_data() {
					while (_data_start < _pos) {
						const size_t n = std::min(_pos - _data_start, max_data);
						put(_to(_after_data ? PartTagsAfterData : PartTags), TagData | (n - 1), 1);
						_after_data = true;
						_put_fresh(_data_start * _unit, n * _unit);
						_data_start += n;
					}
			}

			data_view _in;
			size_t _unit	   = 1;
			bool _continues	   = false;
			double _split_gain = 0;
			std::array<buffer, PartCount> _parts;
			buffer _neighbours;
			static constexpr std::uint32_t unknown = ~std::uint32_t { 0 }; // the decoder knows a distance here, but we do not
			size_t _pos = 0, _data_start = 0, _last_distance = 1, _second_distance = 1;
			bool _after_data = false;
		};

		// Fast and high modes: takes the block that saves the most bytes at each position.
		template<size_t Fixed>
		void plan_greedy(chunk_segment segment, size_t any_unit, size_t diff_step, bool strong, block_writer& out) {
			const data_view in = segment.data;
			const size_t unit = Fixed ? Fixed : any_unit, before = segment.before / unit;
			const size_t total = in.size() / unit; // positions and lengths are in units
			const byte_t* data = in.data();
			match_history history(segment.with_past(), unit, segment.past / unit, strong ? pack_mode::High : pack_mode::Fast);

			constexpr size_t good_enough = 64; // with a copy of this many bytes we do not look for a longer one

			// How many units in a row from `pos` on are the same as `distance` earlier?
			auto count_equal			 = [&](size_t pos, size_t distance, size_t limit) {
				const byte_t* now = data + pos * unit;
				return common_bytes(now - distance * unit, now, std::min(limit, total - pos) * unit) / unit;
			};
			// How many units in a row from `pos` on differ only a little from those `step` units back?
			auto count_similar = [&](size_t pos, size_t step) {
				size_t n = 0;
					while (n < max_diff_count && pos + n < total && is_similar(data + (pos + n) * unit, step * unit, unit) &&
						   count_equal(pos + n, 1, 2) < 2) {
						++n; // leave repeats to COPY
					}
				return n;
			};
			// The best block at `pos` and how many bytes it saves. `inside_data`: does it interrupt a DATA?
			auto find_block = [&](size_t pos, bool inside_data) {
				planned_block best;
				std::ptrdiff_t best_saved = 0;
				auto offer				  = [&](tag_type tag, size_t count, size_t cost, size_t distance = 0) {
					// An interrupted DATA has to start again afterwards, and that costs a byte.
					const auto saved =
					  static_cast<std::ptrdiff_t>(count * unit) - static_cast<std::ptrdiff_t>(cost + inside_data);
						if (count > 0 && saved > best_saved) { best = { tag, count, distance }, best_saved = saved; }
				};
					if (pos > 0) {
						const size_t n = count_equal(pos, 1, max_count);
						offer(TagCopy, n, 1 + (out.last_distance() != 1 && out.second_distance() != 1) + (n >= 32), 1);
							if (n >= 20) {
								return std::pair(best, best_saved); // so good that we look no further
							}
					}
					if (before + pos >= out.last_distance()) {
						const size_t n = count_equal(pos, out.last_distance(), max_count);
						offer(TagCopy, n, 1 + (n >= 32), out.last_distance());
							if (!strong && best_saved >= 6) { return std::pair(best, best_saved); }
					}
					if (before + pos >= out.second_distance()) {
						const size_t n = count_equal(pos, out.second_distance(), max_count);
						offer(TagCopy, n, 1 + (n >= 32), out.second_distance());
					}
				size_t far_distance = 0;
					if (const size_t n = std::min(segment.far_count(pos, unit, far_distance), max_count); n > 0) {
						offer(TagCopy, n, 1 + distance_kind(far_distance) + (n >= 32), far_distance);
							if (n * unit >= good_enough) { return std::pair(best, best_saved); }
					}
				history.search(pos, [&](size_t distance) {
					// The next places are farther and farther away, so only a longer copy can win.
					// A quick test first: does the unit match by which it has to be longer?
					const size_t next = pos + best.count;
						if (next >= total) { return false; }
					const byte_t* now = data + next * unit;
						if (*now != *(now - distance * unit)) { return true; }
					const size_t n = count_equal(pos, distance, max_count);
					offer(TagCopy, n, 1 + distance_kind(distance) + (n >= 32), distance);
					return n < max_count; // whether to keep looking
				});
					for (const size_t step : { size_t { 1 }, diff_step }) {
							if (pos < step || best_saved >= 6) { break; }
						const size_t n = count_similar(pos, step);
						offer(TagDiff, n, 1 + (n >= 16) + (n * unit + 1) / 2, step);
							if (diff_step == 1) { break; }
					}
				return std::pair(best, best_saved);
			};

			constexpr size_t long_enough = 32; // with this many bytes we do not check whether it gets better further on
				while (out.position() < total) {
					auto [best, saved] = find_block(out.position(), out.pending_data() > 0);
					// High mode looks one step ahead: maybe a better block starts one unit later?
					// This does not pay with large units, because the skipped one has to go to DATA,
					// or when we have a cheap copy with a remembered distance.
					const bool cheap =
					  best.tag == TagCopy && (best.distance == out.last_distance() || best.distance == out.second_distance());
						if (strong && unit < 3 && !cheap && best.count > 0 && best.count * unit < long_enough &&
							out.position() + 1 < total) {
							const auto [next, next_saved] = find_block(out.position() + 1, true);
								if (next_saved > saved) {
									out.skip(1);
									best = next;
								}
						}
						if (best.count > 0) { out.write(best); }
						// When nothing matches for long, move in larger and larger steps.
						else {
							out.skip(std::min({ total - out.position(), 1 + (out.pending_data() * unit >> (strong ? 8u : 6u)),
								size_t { 16 } }));
						}
				}
		}

		// How many bits does it cost to write each byte in each stream? We count in 1/16 of a bit.
		// It depends on how frequent the byte is.
		// The counts are corrected as we go: learn() adds what was written since the last time.
		class block_costs {
		public:
			std::array<std::array<std::uint32_t, 256>, PartFresh + fresh_kinds> byte;
			std::array<std::uint32_t, 16> difference; // one 4-bit difference

			block_costs() {
					for (auto& part : byte) { part.fill(8 * 16); }
				difference.fill(4 * 16);
			}

			// From now on we learn from another block_writer. What we already know stays, but counts less, because
			// the new one chooses its blocks differently.
			void start_again() {
				_seen = {};
					for (auto& counts : _counts) {
							for (float& count : counts) { count *= 0.3f; }
					}
			}

			void learn(const block_writer& writer) {
					for (auto& counts : _counts) {
						// Old bytes count less and less, because the data may change.
						const float all = std::accumulate(counts.begin(), counts.end(), 0.0f);
							if (all > remembered) {
									for (float& count : counts) { count *= remembered / all; }
							}
					}
					for (size_t p = 0; p < PartCount; ++p) {
						const buffer& part = writer.parts()[p];
							for (size_t i = _seen[p]; i < part.size(); ++i) {
								++_counts[p < PartFresh ? p : PartFresh + kind_of(writer.neighbours()[i])][part[i]];
							}
						_seen[p] = part.size();
					}

					for (size_t p = 0; p < byte.size(); ++p) { _set_prices(_counts[p], byte[p]); }
				std::array<float, 16> nibbles {};
					for (size_t b = 0; b < 256; ++b) {
						nibbles[b & 15u] += _counts[PartDifferences][b], nibbles[b >> 4u] += _counts[PartDifferences][b];
					}
				_set_prices(nibbles, difference);
			}

		private:
			static constexpr float remembered = 15000;

			template<size_t N>
			static void _set_prices(const std::array<float, N>& counts, std::array<std::uint32_t, N>& prices) {
				constexpr float never = 0.3f; // a byte that has not occurred may still appear
				const float all		  = std::log2(std::accumulate(counts.begin(), counts.end(), never * N));
					for (size_t i = 0; i < N; ++i) {
						prices[i] = static_cast<std::uint32_t>(16 * std::min(14.0f, all - std::log2(counts[i] + never)));
					}
			}

			std::array<std::array<float, 256>, PartFresh + fresh_kinds> _counts {};
			std::array<size_t, PartCount> _seen {};
		};

		// Max and ultra modes: finds the cheapest sequence of blocks, like the shortest route on a map.
		//   Positions in the data are cities, and every possible block is a road from `pos` to `pos + count`
		//   whose length is its cost in bits. We go from the start and remember the cheapest known way
		//   to reach each city. In the end we read the route backwards.
		template<size_t Fixed>
		void plan_best(chunk_segment segment, size_t any_unit, size_t diff_step, block_costs& costs, bool use_diff, bool thorough,
		  std::uint32_t average, block_writer& out) {
			const data_view in = segment.data;
			const size_t unit = Fixed ? Fixed : any_unit, before = segment.before / unit;
			const size_t total = in.size() / unit;
			const byte_t* data = in.data();
			// Ultra mode searches with a tree: it finds almost everything, but takes long. Tables are enough for max mode.
			std::optional<match_tree> tree;
			std::optional<match_history> history;
				if (thorough) { tree.emplace(segment.with_past(), unit, segment.past / unit); }
				else { history.emplace(segment.with_past(), unit, segment.past / unit, pack_mode::Max); }

			// We also skip a position that is only this much more expensive than the next one: at most 2 bits and no more than one unit costs.
			const std::uint32_t close_enough = thorough ? 0 : std::min<std::uint32_t>(2 * 16, average);

			// The cost of the first byte of a block (and `extra`) for every number of units, separately after DATA.
			using tag_costs = std::array<std::array<std::uint32_t, max_count + 1>, 7>; // 0-3: COPY by kk, 4: COPY2, 5-6: DIFF
			std::array<tag_costs, 2> all_tag_costs {};
			auto fill_tag_costs = [&] {
				for (size_t after = 0; after < 2; ++after) {
						for (size_t kind = 0; kind < 7; ++kind) {
								for (size_t n = 1, field = kind < 5 ? 31 : 15; n <= field + 256; ++n) {
									const size_t tag = kind < 4	 ? TagCopy | kind << 5u :
													   kind == 4 ? size_t { TagCopy2 } :
																   TagDiff | (kind - 5) << 4u;
									all_tag_costs[after][kind][n] =
									  costs.byte[after ? PartTagsAfterData : PartTags][tag | std::min(n - 1, field)] +
									  (n > field ? costs.byte[PartExtra][n - field - 1] : 0);
								}
						}
				}
			};
			fill_tag_costs();

			struct place_t {
				std::uint32_t price, last_distance, second_distance, distance; // the cheapest way here and the last block on it
				std::uint16_t count;
				tag_type tag;
				byte_t data_count; // how many units the open DATA already has
			};

			constexpr size_t window			  = 1u << 14u; // this many positions are computed at once
			constexpr size_t long_enough	  = 64;		   // we do not try to shorten a copy this long
			constexpr std::uint32_t unreached = ~std::uint32_t { 0 };
			constexpr std::uint32_t start_price =
			  1000; // not 0, because a longer DATA may be cheaper, and an unsigned price must not fall below zero
			std::vector<place_t> places;
			std::array<std::vector<std::uint32_t>, 2> similar, difference_cost; // for step 1 and `diff_step`
			std::vector<planned_block> route;

				while (out.position() < total) {
					const size_t start = out.position(), size = std::min(total - start, window);
					places.assign(size + 1, { unreached, 0, 0, 0, 0, TagData, 0 });
					places[0]			 = { start_price, static_cast<std::uint32_t>(out.last_distance()),
						static_cast<std::uint32_t>(out.second_distance()), 0, 0, TagData,
						static_cast<byte_t>(out.pending_data() % max_data) };

					// From each position: how many units in a row suit DIFF, and what do their differences cost.
					const size_t steps[] = { 1, diff_step }, diff_kinds = !use_diff ? 0 : diff_step > 1 ? 2 : 1;
						for (size_t k = 0; k < diff_kinds; ++k) {
							similar[k].assign(size + 1, 0);
							difference_cost[k].assign(size + 1, 0);
								for (size_t i = size; i-- > 0;) {
									difference_cost[k][i] = difference_cost[k][i + 1];
									const byte_t* now	  = data + (start + i) * unit;
										if (start + i < steps[k] || !is_similar(now, steps[k] * unit, unit)) { continue; }
									similar[k][i] = similar[k][i + 1] + 1;
										for (size_t b = 0; b < unit; ++b) {
											difference_cost[k][i] +=
											  costs.difference[static_cast<byte_t>(now[b] - (now - steps[k] * unit)[b] + 8)];
										}
								}
						}

						for (size_t i = 0; i < size; ++i) {
							const place_t here = places[i];
								if (here.price == unreached) { continue; }
								// If the next position can be reached just as cheaply, it is not worth leaving from here.
								if (i + 1 < size && places[i + 1].price <= here.price + close_enough) { continue; }
							const tag_costs& tag_cost = all_tag_costs[here.data_count > 0];
							const size_t pos = start + i, limit = std::min(max_count, size - i);
							auto count_equal = [&](size_t distance) {
								const byte_t* now = data + pos * unit;
								return common_bytes(now - distance * unit, now, limit * unit) / unit;
							};
							auto arrive = [&](size_t count, std::uint32_t price, tag_type tag, size_t distance,
											size_t last_distance, size_t data_count = 0) {
								if (price < places[i + count].price) {
									places[i + count] = { price, static_cast<std::uint32_t>(last_distance),
										last_distance == here.last_distance ? here.second_distance : here.last_distance,
										static_cast<std::uint32_t>(distance), static_cast<std::uint16_t>(count), tag,
										static_cast<byte_t>(data_count) };
								}
							};
							size_t longest	= 0;
							// A block can also be shortened, so we try every length from `least` to `n`.
							auto arrive_all = [&](size_t least, size_t n, size_t kind, std::uint32_t price, tag_type tag,
												size_t distance, size_t last_distance) {
								if (n >= long_enough) { least = n; }
								for (size_t count = least; count <= n; ++count) {
									arrive(count, price + tag_cost[kind][count], tag, distance, last_distance);
								}
							longest = std::max(longest, n);
							};

							// A DATA with n+1 units replaces a DATA with n, so we only pay the difference.
							std::uint32_t price = here.price + costs.byte[PartTags][TagData | here.data_count] -
												  (here.data_count == 0 ? 0 : costs.byte[PartTags][here.data_count - 1u]);
								for (size_t b = 0; b < unit; ++b) {
									price += costs.byte[PartFresh + kind_of(pos > 0 ? data[(pos - 1) * unit + b] : 0)]
													   [data[pos * unit + b]];
								}
							arrive(1, price, TagData, 0, here.last_distance, (here.data_count + 1) % max_data);

								if (before + pos >= here.last_distance) {
									arrive_all(1, count_equal(here.last_distance), 0, here.price, TagCopy, here.last_distance,
									  here.last_distance);
								}

								if (before + pos >= here.second_distance && here.second_distance != here.last_distance) {
									arrive_all(1, count_equal(here.second_distance), 4, here.price, TagCopy, here.second_distance,
									  here.second_distance);
								}
								if (pos > 0 && here.last_distance != 1 && here.second_distance != 1) {
									arrive_all(1, count_equal(1), 1, here.price + costs.byte[PartDistance1][0], TagCopy, 1, 1);
								}

							// The cost of the distance in a COPY, without the first byte.
							auto distance_price = [&](size_t distance, size_t bytes) {
								std::uint32_t sum = 0;
									for (size_t b = 0; b < distance_bytes[bytes]; ++b) {
										sum += costs.byte[distance_part(bytes, b)][(distance - 1) >> (8 * b) & 255u];
									}
								return sum;
							};
							size_t far_distance = 0;
								if (const size_t n = std::min(segment.far_count(pos, unit, far_distance), limit); n > longest) {
									const size_t bytes = distance_kind(far_distance);
									arrive_all(1, n, bytes, here.price + distance_price(far_distance, bytes), TagCopy,
									  far_distance, far_distance);
								}

								if (longest < long_enough) {
									std::array<size_t, 4>
									  reached; // how long a copy we already have with distances of kind 1, 2, 3
									reached.fill(units_for(3, unit) - 1);
									auto offer = [&](size_t distance, size_t n) {
										const size_t bytes = distance_kind(distance);
											if (distance > max_distance || n <= reached[bytes]) { return; }
										arrive_all(reached[bytes] + 1, n, bytes, here.price + distance_price(distance, bytes),
										  TagCopy, distance, distance);
											for (size_t k = bytes; k < 4; ++k) { reached[k] = std::max(reached[k], n); }
									};
										if (tree) {
												for (const auto [distance, bytes] : tree->search(pos)) {
													offer(distance, std::min(bytes / unit, limit));
												}
										}
										else {
											history->search(pos, [&](size_t distance) {
												// A quick test first: does the unit match by which the copy has to be longer?
												const size_t next = reached[distance_kind(distance)];
													if (next >= limit) { return false; }
												const byte_t* now = data + (pos + next) * unit;
													if (*now == *(now - distance * unit)) {
														offer(distance, count_equal(distance));
													}
												return longest < long_enough; // whether to keep looking
											});
										}
								}
								for (size_t k = 0; k < diff_kinds; ++k) {
									const size_t n = std::min({ size_t { similar[k][i] }, max_diff_count, limit });
										for (size_t count = 1; count <= n; count = count < 32 || count == n ? count + 1 : n) {
											arrive(count,
											  here.price + tag_cost[5 + k][count] + difference_cost[k][i] -
												difference_cost[k][i + count] + (count * unit % 2 ? costs.difference[0] : 0),
											  TagDiff, steps[k], here.last_distance);
										}
								}
								if (longest >= long_enough) {
									i += longest - 1; // we take a long copy as a whole right away
								}
						}

					route.clear();
						for (size_t i = size; i > 0; i -= places[i].count) {
							route.push_back({ places[i].tag, places[i].count, places[i].distance });
						}
						for (const planned_block& block : std::views::reverse(route)) {
								if (block.tag == TagData) { out.skip(block.count); }
								else { out.write(block); }
						}
					costs.learn(out);
					fill_tag_costs();
				}
		}

		// The data of a chunk after the filter. Without a filter it is the same data, and `room` stays empty.
		inline data_view filter_chunk(data_view in, const chunk_settings& c, buffer& room) {
				if (c.filter == filter_type::None) { return in; }
				if (c.filter == filter_type::Delta) { room = delta_forward(in, c.step); }
				else {
					room = buffer(in.begin(), in.end());
						if (c.filter == filter_type::X86) { x86_filter(room, true); }
						if (c.filter == filter_type::Arm64) { arm64_filter(room, true); }
						if (c.filter == filter_type::UnitByte || c.filter == filter_type::UnitByteStep) {
							unit_byte_filter(room, c.unit, c.phase, true);
						}
						if (c.filter == filter_type::UnitByteStep) { step_filter(room, c.step * c.unit, true); }
						if (c.filter == filter_type::Predict16) { predict16_filter(room, c.step, c.phase, true); }
						if (c.filter == filter_type::Parts) { parts_filter(room, c, true); }
				}
			return room;
		}

		// Packs one segment of filtered data. `Fixed` is the unit size known at compile time (faster code) or 0.
		template<size_t Fixed>
		block_writer pack_segment(const chunk_segment& segment, const encode_settings& s, const chunk_settings& c) {
			const data_view in	   = segment.data;
			const bool used_step   = c.filter == filter_type::Delta || c.filter == filter_type::UnitByteStep ||
									 c.filter == filter_type::Predict16 || c.filter == filter_type::Parts;
			const size_t diff_step = used_step ? 1 : c.step; // these filters have already used the step

			const bool route	   = s.mode >= pack_mode::Max; // look for the cheapest route?
			// 16 streams unpack more slowly, so the faster modes only use them for a clear gain.
			block_writer greedy(in, c.unit, segment.continues, 0.02);
			plan_greedy<Fixed>(segment, c.unit, diff_step, s.mode == pack_mode::High, greedy);
			greedy.close();
				if (!route) { return greedy; }

			// We learn the costs of bytes from a quick packing of the same data.
			block_costs costs;
			costs.learn(greedy);
			costs.start_again();
			block_writer best(in, c.unit, segment.continues);
			// DIFF takes long to compute, so we skip it if the quick packing hardly used it.
			const bool use_diff = greedy.parts()[PartDifferences].size() * 200 > in.size();
			// How much does a unit cost on average, in 1/16 of a bit?
			const size_t quick	= std::transform_reduce(greedy.parts().begin(), greedy.parts().end(), size_t { 0 }, std::plus {},
			  [](const buffer& part) { return part.size(); });
			const auto average	= static_cast<std::uint32_t>(quick * 128 * c.unit / in.size());
			auto plan			= [&](const chunk_segment& part, block_writer& out) {
				plan_best<Fixed>(part, c.unit, diff_step, costs, use_diff, s.mode == pack_mode::Ultra, average, out);
			};
			// The best blocks are different from the quick ones, so we first practice on the beginning, only to learn better costs.
			chunk_segment beginning = segment;
			beginning.data			= in.first(std::min(in.size() / 4, size_t { 256 } << 10u));
			beginning.past			= 0;
			block_writer practice(beginning.data, c.unit, segment.continues);
			plan(beginning, practice);
			costs.start_again();
			plan(segment, best);
			best.close();
			return best;
		}

		// Packs data that has nothing to do with any earlier data.
		inline packed_streams pack_segment_alone(data_view in, const encode_settings& s, const chunk_settings& c) {
			buffer room;
			const chunk_segment all { filter_chunk(in, c, room), 0, {} };
			return with_unit(c.unit, [&]<size_t Fixed> { return pack_segment<Fixed>(all, s, c); }).finish();
		}

		// Which stride suits the delta filter? The one with the smallest average difference between bytes:
		// 4 for 16-bit stereo music, the length of a record for tables.
		inline size_t find_stride(data_view sample) {
			size_t best			   = 1;
			std::uint64_t smallest = ~std::uint64_t { 0 };
				for (size_t stride = 1; stride <= 64 && 2 * stride < sample.size(); ++stride) {
					std::uint64_t sum = 0;
						for (size_t i = stride; i < sample.size(); ++i) {
							const auto difference = static_cast<byte_t>(sample[i] - sample[i - stride]);
							sum += std::min<unsigned>(difference, 256u - difference);
						}
						if (sum + sum / 32 < smallest) { // a multiple of the same stride gives almost the same
							smallest = sum;
							best	 = stride;
						}
				}
			return best;
		}

		// A sample of a piece of data: a few slices spread evenly from start to end.
		inline buffer take_sample(data_view in, size_t unit, size_t pieces, size_t piece) {
			const size_t align = std::lcm(border, unit); // a slice starts at the beginning of a unit, for every unit we try
			buffer sample;
				if (in.size() <= pieces * piece) { append(sample, in); }
				else {
						for (size_t i = 0; i < pieces; ++i) {
							const size_t start = (in.size() - piece) / (pieces - 1) * i;
							append(sample, in.subspan(start / align * align, piece / align * align));
						}
				}
			return sample;
		}

		inline buffer small_sample(data_view in, size_t unit) { return take_sample(in, unit, 4, 8u << 10u); }

		inline buffer large_sample(data_view in, size_t unit, pack_mode mode) {
			return take_sample(in, unit, 8, mode == pack_mode::Fast ? 16u << 10u : 32u << 10u);
		}

		// Which ways of dividing into parts may suit the data? We count how short the bytes of each part would be on their own,
		// and return only the ways clearly better than leaving the data as it is, usually none.
		inline std::vector<chunk_settings> find_parts(data_view sample) {
			constexpr size_t most = 16;
			using byte_counts	  = std::array<std::uint32_t, 256>;
			std::array<byte_counts, most> by_place {};
				for (size_t i = 0; i < sample.size(); ++i) { ++by_place[i % most][sample[i]]; }

			// The size in bits of bytes with these counts, together with a table of codes.
			auto bits_of = [](const byte_counts& counts) {
				const auto all = static_cast<float>(std::accumulate(counts.begin(), counts.end(), 0u));
				float bits	   = 0;
					for (const std::uint32_t n : counts) {
							if (n > 0) { bits += static_cast<float>(n) * std::log2(all / static_cast<float>(n)) + 4; }
					}
				return bits;
			};
			auto add = [](byte_counts& to, const byte_counts& from) {
				for (size_t i = 0; i < 256; ++i) { to[i] += from[i]; }
			};
			byte_counts whole {};
				for (const byte_counts& counts : by_place) { add(whole, counts); }

			struct way {
				size_t block, starts;
			};

			constexpr way ways[] = {
				{ 2,  0b11				 },
				{ 4,  0b1111			 },
				  { 8,	0b1111'1111		   }, // numbers: every byte on its own
				{ 8,  0b10001			 },
				   { 8,	 0b101				},
				{ 16, 0b1'0001'0000'0101 },
				   { 16, 0b101'0000'0101	}
			}; // textures: BC1, BC4, BC3, BC5
			const float enough = bits_of(whole) * 0.96f;
			std::vector<chunk_settings> good;
				for (const auto [block, starts] : ways) {
					float smallest = enough;
					chunk_settings best { 1, filter_type::Parts, starts };
						for (size_t first = 0; first < block; first += block > 4 ? 4 : block) {
							float bits = 0;
								for (size_t start = 0, end; start < block; start = end) {
									byte_counts part {};
										for (end = start; end == start || (end < block && (starts >> end & 1u) == 0); ++end) {
												for (size_t place = first + end; place < first + most; place += block) {
													add(part, by_place[place % most]);
												}
										}
									bits += bits_of(part);
								}
								if (bits < smallest) {
									smallest   = bits;
									best.phase = first + 16 * (block - 1);
								}
						}
						if (smallest < enough) { good.push_back(best); }
				}
			return good;
		}

		// The chosen settings and the size of the large sample packed with them (0: not checked).
		struct settings_choice {
			chunk_settings settings;
			size_t sample_size = 0;
		};

		// Chooses the settings by quickly packing a sample of the data in various ways. The small sample is
		// the qualifying round. The best go on to a final on the large sample, but only if the result was close.
		inline settings_choice choose_settings(data_view in, encode_settings s) {
			const pack_mode mode = std::exchange(s.mode, pack_mode::Fast);
			const buffer sample	 = small_sample(in, s.unit);

			struct candidate_t {
				size_t size;
				chunk_settings settings;
				bool preferred;
			};

			std::vector<candidate_t> candidates;
			// A change has to bring a clear gain: about 3%, and the x86 filter about 11%. It breaks repeats between
			// similar programs, and a sample does not show that.
			auto margin	 = [](const chunk_settings& c) { return c.filter == filter_type::X86 ? 9u : 32u; };
			auto measure = [&](data_view data, const chunk_settings& c, bool preferred) {
				const size_t size = pack_segment_alone(data, s, c).content.size();
				return preferred ? size : size + size / margin(c);
			};
			auto attempt = [&](chunk_settings c, bool preferred = true) {
				candidates.push_back({ measure(sample, c, preferred), c, preferred });
			};

			attempt({ s.unit });
				if (!s.force_unit) {
						for (const size_t unit : { 1, 2, 3, 4, 8 }) {
								if (unit != s.unit) { attempt({ unit }, false); }
						}
				}

			const size_t unit = std::ranges::min_element(candidates, {}, &candidate_t::size)->settings.unit,
						 step = find_step(in, unit);
			auto allowed	  = [&](filter_type filter) {
				return s.filter ? *s.filter == filter :
								  filter == filter_type::None || filter == filter_type::X86 || filter == filter_type::Arm64 ||
									!s.force_unit;
			};
				if (!allowed(filter_type::None)) {
					candidates.clear(); // a forced filter: the attempts so far do not count
				}
			const bool forced = s.filter.has_value();
				if (allowed(filter_type::None) && step > 1) { attempt({ unit, filter_type::None, step }); }
				if (allowed(filter_type::X86)) { attempt({ unit, filter_type::X86, 1 }, forced); }
				if (allowed(filter_type::X86) && forced && step > 1) { attempt({ unit, filter_type::X86, step }); }
				if (allowed(filter_type::Arm64)) { attempt({ unit, filter_type::Arm64, 1 }, forced); }
				if (allowed(filter_type::Delta)) {
					attempt({ 1, filter_type::Delta, find_stride(sample) }, forced);
						if (step > 1 && step * unit < 65536) { attempt({ 1, filter_type::Delta, step * unit }, forced); }
				}

			// If a unit of 3 or 4 is the best, try subtracting one of its bytes from its neighbours, each in turn,
			// and then also the unit one `step` back. We do not know what the data is, so the size of the sample decides.
			const bool fits_unit = unit == 3 || unit == 4;
				if ((fits_unit || forced) && (allowed(filter_type::UnitByte) || allowed(filter_type::UnitByteStep))) {
					const size_t size = fits_unit ? unit : 3;
					std::vector<candidate_t> tries;
						for (size_t chosen = 0; chosen < size; ++chosen) {
							const chunk_settings c { size, filter_type::UnitByte, fits_unit ? step : 1, chosen };
							tries.push_back({ measure(sample, c, forced), c, forced });
						}
					const candidate_t best = *std::ranges::min_element(tries, {}, &candidate_t::size);
						if (allowed(filter_type::UnitByte)) { candidates.push_back(best); }
						if (allowed(filter_type::UnitByteStep) && (step > 1 || forced)) {
							attempt({ size, filter_type::UnitByteStep, step, best.settings.phase }, forced);
						}
				}
				// If delta with an even stride helps, also try predicting 16-bit numbers.
				if (allowed(filter_type::Predict16)) {
					const size_t stride = find_stride(sample);
						if (forced || (std::ranges::min_element(candidates, {}, &candidate_t::size)->settings.filter ==
										  filter_type::Delta &&
										stride % 2 == 0 && stride <= 16)) {
								for (const size_t phase : { 0, 1 }) {
										for (const size_t numbers : { 2, 4 }) {
											attempt({ numbers, filter_type::Predict16, stride % 2 != 0 ? 2 : stride, phase },
											  forced);
										}
								}
						}
				}

				if (allowed(filter_type::Parts)) {
						for (const chunk_settings& parts : find_parts(sample)) { attempt(parts, forced); }
						if (candidates.empty()) {
							attempt({ 1, filter_type::Parts, 0b11, 16 },
							  forced); // forced, but no way suits the data: blocks of 2 bytes
						}
				}

			std::ranges::stable_sort(candidates, {}, &candidate_t::size);
			const size_t close = candidates[0].size + candidates[0].size / 8 + 100;
			size_t finalists   = 1;
				while (finalists < std::min<size_t>(candidates.size(), 3) && candidates[finalists].size <= close) { ++finalists; }
				if (finalists == 1) { return { candidates[0].settings }; }
			candidates.resize(finalists);
			const buffer large = large_sample(in, s.unit, mode);
				for (candidate_t& c : candidates) { c.size = measure(large, c.settings, c.preferred); }
			const candidate_t& best = *std::ranges::min_element(candidates, {}, &candidate_t::size);
			return { best.settings,
				best.preferred ? best.size : best.size * margin(best.settings) / (margin(best.settings) + 1) };
		}

		// A piece of data that goes to one chunk.
		struct data_piece {
			size_t start = 0, size = 0;
			chunk_settings settings;
			size_t sample_size = 0; // see Choice
		};

		// A sample does not show distant repeats, and a filter breaks them: it changes bytes, so they no longer match earlier ones.
		// So a piece of which more than a quarter repeats from far away takes the settings of the place it repeats.
		inline void keep_repeats(data_view in, std::span<data_piece> pieces, const encode_settings& s) {
			const chunk_settings plain { s.unit };
			auto changes_bytes = [&](const data_piece& piece) {
				return piece.settings.filter != filter_type::None || piece.settings.unit != plain.unit;
			};
				if (std::ranges::none_of(pieces, changes_bytes)) {
					return; // usually we stop here
				}

			std::vector<size_t> ends;
				for (const data_piece& piece : pieces) { ends.push_back(piece.start + piece.size); }
			std::vector<std::vector<far_copy>> found(pieces.size());
			find_far(in, ends, found, 5, [](size_t) {});
			// Calls use(source, size) for the repeats of piece number i, with the number of the piece they come from.
			auto repeats_of = [&](size_t i, auto&& use) {
				for (const far_copy& copy : found[i]) {
					size_t from		= std::max(copy.start, ends[i] - pieces[i].size) - copy.distance;
					const size_t to = std::min(copy.end, ends[i]) - copy.distance;
						for (auto k = static_cast<size_t>(std::ranges::upper_bound(ends, from) - ends.begin()); from < to;
						  from		= ends[k++]) {
							use(k, std::min(to, ends[k]) - from);
						}
				}
			};
				for (size_t i = 0; i < pieces.size(); ++i) {
					std::vector<size_t> repeated(i + 1); // how much comes from each earlier piece
					repeats_of(i, [&](size_t source, size_t size) { repeated[source] += size; });
						if (std::accumulate(repeated.begin(), repeated.end(), size_t { 0 }) <= pieces[i].size / 4) { continue; }
					const data_piece& source = pieces[static_cast<size_t>(std::ranges::max_element(repeated) - repeated.begin())];
						if (source.settings == pieces[i].settings) { continue; }
					pieces[i].settings	  = source.settings;
					pieces[i].sample_size = 0;
				}
			// Do many repeats still join pieces with different settings? Then both go back to the default ones.
			std::vector<size_t> lost(pieces.size());
				for (size_t i = 0; i < pieces.size(); ++i) {
					repeats_of(i, [&](size_t source, size_t size) {
						if (pieces[source].settings != pieces[i].settings) { lost[source] += size, lost[i] += size; }
					});
				}
				for (size_t i = 0; i < pieces.size(); ++i) {
						if (lost[i] > pieces[i].size / 4 && changes_bytes(pieces[i])) {
							pieces[i].settings = plain, pieces[i].sample_size = 0;
						}
				}
		}

		// Divides the data into chunks. First it cuts the data into small pieces and chooses settings
		// for each, and then joins a piece to the previous chunk if the settings of that chunk are
		// almost as good for it. A new chunk does not see short repeats from before it, so it only
		// pays with a clear gain.
		inline std::vector<data_piece> split_into_chunks(data_view in, const encode_settings& s, progress_counter& progress) {
			const size_t piece_size =
			  std::min<size_t>(s.chunk, s.mode <= pack_mode::High ? 2u << 20u : 1u << 20u) / border * border;
			std::vector<data_piece> pieces((in.size() + piece_size - 1) / piece_size);
			auto data_of = [&](const data_piece& piece) { return in.subspan(piece.start, piece.size); };

			in_parallel(pieces.size(), s.threads, [&](size_t i) {
				pieces[i].start = i * piece_size;
				pieces[i].size	= std::min(piece_size, in.size() - pieces[i].start);
				progress.add();
					if (progress.stopped()) { return; }
				const settings_choice choice = choose_settings(data_of(pieces[i]), s);
				pieces[i].settings			 = choice.settings;
				pieces[i].sample_size		 = choice.sample_size;
			});
				if (progress.stopped()) { return pieces; }
				if (s.mode > pack_mode::Fast && !s.filter && !s.force_unit && !pieces.empty()) { keep_repeats(in, pieces, s); }

			encode_settings quick = s;
			quick.mode			  = pack_mode::Fast;
			auto fits			  = [&](const data_piece& piece, const chunk_settings& other) {
				if (piece.settings == other) { return true; }
			const buffer sample = large_sample(data_of(piece), s.unit, s.mode);
			const size_t own =
			  piece.sample_size > 0 ? piece.sample_size : pack_segment_alone(sample, quick, piece.settings).content.size();
			return pack_segment_alone(sample, quick, other).content.size() <= own + own / 16 + 100;
			};
			// Do the settings of the previous piece fit? Usually this answer is enough, and all threads compute it.
			std::vector<char> fits_previous(pieces.size());
			in_parallel(pieces.size(), s.threads,
			  [&](size_t i) { fits_previous[i] = i > 0 && fits(pieces[i], pieces[i - 1].settings) ? 1 : 0; });

			std::vector<data_piece> areas; // areas with common settings
				for (size_t i = 0; i < pieces.size(); ++i) {
					const bool joins =
					  i > 0 && (areas.back().settings == pieces[i - 1].settings ? fits_previous[i] != 0 :
																				  fits(pieces[i], areas.back().settings));
						if (joins) { areas.back().size += pieces[i].size; }
						else { areas.push_back(pieces[i]); }
				}

			// We divide an area that is too large into equal parts, so that the threads get the same amount of work.
			std::vector<data_piece> chunks;
				for (const data_piece& area : areas) {
					const size_t parts = area.size <= s.chunk ? 1 : (area.size - 1) / (s.chunk - border) + 1;
						for (size_t i = 0; i < parts; ++i) {
							const size_t from = area.size * i / parts / border * border;
							const size_t to	  = i + 1 == parts ? area.size : area.size * (i + 1) / parts / border * border;
							chunks.push_back({ area.start + from, to - from, area.settings });
						}
				}
			return chunks;
		}

		// A chunk ready to be written, with its header. `in` is the data before the filter, `filtered` after it.
		inline buffer finish_chunk(data_view in, data_view filtered, const chunk_settings& c, bool linked,
		  packed_streams packed) {
				if (packed.content.size() >= in.size()) { packed = { buffer(filtered.begin(), filtered.end()) }; }
			buffer out;
			out.reserve(chunk_header_size + packed.content.size());
			put(out, packed.content.size(), 4);
			put(out, in.size(), 4);
			put(out, checksum(in), 4);
			put(out, c.unit, 1);
			put(out, static_cast<size_t>(c.filter), 1);
			put(out, c.phase, 1);
			put(out, (linked ? 1u : 0u) + (packed.split_fresh ? 2u : 0u), 1);
			put(out, c.step, 2);
			append(out, packed.content);
			return out;
		}

		// Packs a chain of chunks that lie in `in` one after another and appends them to `out`.
		//   Each chunk is packed by one thread. A chunk looks for near repeats only in itself, while find_far
		//   finds the long and distant ones earlier, for the whole chain at once.
		inline void encode_chain(data_view in, std::span<const data_piece> pieces, const encode_settings& s, buffer& out,
		  progress_counter& progress) {
			const size_t begin = pieces.front().start;
			const bool linked  = pieces.size() > 1;

			// COPY works on filtered data, so the whole chain has to be in memory already filtered.
			buffer room;
				if (linked) { room.resize(pieces.back().start + pieces.back().size - begin); }
			std::vector<data_view> data(pieces.size());
			std::vector<buffer> rooms(pieces.size());
			in_parallel(pieces.size(), s.threads, [&](size_t i) {
				progress.add();
					if (progress.stopped()) { return; }
				data[i] = filter_chunk(in.subspan(pieces[i].start, pieces[i].size), pieces[i].settings, rooms[i]);
					if (!linked) { return; }
				const auto place = std::span(room).subspan(pieces[i].start - begin, pieces[i].size);
				std::ranges::copy(data[i], place.begin());
				data[i]	 = place;
				rooms[i] = {};
			});

			// Several threads can pack one chunk: each takes a segment, and the last one puts them together.
			struct job_t {
				size_t chunk, segment;
			};

			std::vector<job_t> jobs;
			std::vector<std::vector<block_writer>> written(pieces.size());
			std::vector<std::atomic<size_t>> missing(pieces.size());
			const segment_layout sizes =
			  segment_layout_for(s.mode, pieces.back().start + pieces.back().size - pieces.front().start);
			auto segment_start = [&](size_t i, size_t k) {
				return pieces[i].size * k / written[i].size() / pieces[i].settings.unit * pieces[i].settings.unit;
			};
				for (size_t i = 0; i < pieces.size(); ++i) {
					const size_t count = (pieces[i].size - 1) / sizes.size + 1;
						for (size_t k = 0; k < count; ++k) { jobs.push_back({ i, k }); }
					written[i].resize(count);
					missing[i] = count;
				}

			// Job 0 looks for distant repeats, and the others pack one segment each as soon as the list of its chunk is ready.
			std::vector<std::vector<far_copy>> distant(pieces.size());
			std::vector<size_t> ends;
				for (const data_piece& piece : pieces) { ends.push_back(piece.start + piece.size - begin); }
			chunk_progress listed(pieces.size());
			auto list_ready = [&](size_t i) {
				// High and max modes do not use copies that would make threads wait for each other when unpacking,
				// unless the file would grow clearly without them. Ultra mode takes everything.
				if (s.mode < pack_mode::Ultra) {
					size_t waiting = 0;
						for (const far_copy& copy : distant[i]) {
								if (copy.waits) { waiting += std::min(copy.end, ends[i]) - copy.start; }
						}
						if (waiting < pieces[i].size / 20) {
							std::erase_if(distant[i], [](const far_copy& copy) { return copy.waits; });
						}
				}
			listed.set(i, 1);
			progress.add();
			};
			std::vector<buffer> chunks(pieces.size());
			const bool search	   = jobs.size() > 1; // a segment does not see distant repeats by itself, even in the same chunk
			const size_t first_job = search ? 1 : 0;
			in_parallel(jobs.size() + first_job, s.threads, [&](size_t job) {
				// If the search throws an exception, nobody may wait for its lists.
				const at_exit searched([&, first = search && job == 0] {
					if (first) {
							for (size_t i = 0; i < pieces.size(); ++i) { listed.set(i, 1); }
					}
				});
					if (progress.stopped()) { return; }
					if (search && job == 0) {
						find_far(linked ? data_view(room) : data[0], ends, distant, s.mode == pack_mode::High ? 3 : 2,
						  list_ready);
						return;
					}
				const auto [i, k] = jobs[job - first_job];
					if (search) { listed.wait_for(i, 1); }
				const chunk_settings& c = pieces[i].settings;
				const size_t start		= segment_start(i, k),
							 end		= k + 1 == written[i].size() ? pieces[i].size : segment_start(i, k + 1);
				// Without the data right before the segment, its start would not know short repeats. Only ultra mode
				// also uses the end of the previous chunk, because then threads that unpack have to wait for each other.
				const size_t before		= pieces[i].start - begin + start,
							 known		= s.mode == pack_mode::Ultra && (before - start) % c.unit == 0 ? before : start;
				const chunk_segment segment { data[i].subspan(start, end - start), before, distant[i],
					std::min(known, sizes.past) / c.unit * c.unit, k > 0 };
				written[i][k] = with_unit(c.unit, [&]<size_t Fixed> { return pack_segment<Fixed>(segment, s, c); });
				progress.add(end - start);
					if (--missing[i] > 0) { return; }

				block_writer& all = written[i][0];
					for (const block_writer& next : written[i] | std::views::drop(1)) { all.add(next); }
				chunks[i] = finish_chunk(in.subspan(pieces[i].start, pieces[i].size), data[i], c, i > 0, all.finish());
				written[i].clear();
				written[i].shrink_to_fit();
			});
				for (const buffer& chunk : chunks) { append(out, chunk); }
		}

		// Every file of a folder in chunks of its own (a chain). No chunk needs data from another file, so to get one
		// file it is enough to unpack only its chunks.
		inline std::vector<std::vector<data_piece>> split_into_files(data_view in, const encode_settings& s,
		  std::span<const std::uint64_t> files, progress_counter& progress) {
			std::vector<std::vector<data_piece>> chains(files.size());
			in_parallel(chains.size(), s.threads, [&](size_t i) {
				progress.add();
					if (progress.stopped()) { return; }
				const auto start   = static_cast<size_t>(files[i]),
						   size	   = static_cast<size_t>(i + 1 < files.size() ? files[i + 1] : in.size()) - start;
				const size_t parts = size == 0 ? 0 : (size - 1) / (s.chunk - border) + 1;
					for (size_t k = 0; k < parts; ++k) {
						const size_t from = start + size * k / parts / border * border;
						const size_t to	  = k + 1 == parts ? start + size : start + size * (k + 1) / parts / border * border;
						chains[i].push_back({ from, to - from, choose_settings(in.subspan(from, to - from), s).settings });
					}
			});
			return chains;
		}

		// Packs data that does not copy from any earlier data. `files` are places in this data.
		inline buffer encode_block(data_view in, const encode_settings& s, std::span<const std::uint64_t> files,
		  progress_counter& progress) {
			std::vector<buffer> packed;
				if (!files.empty()) {
					const auto chains = split_into_files(in, s, files, progress);
					packed.resize(chains.size());
					encode_settings one = s;
					one.threads			= 1;
					in_parallel(chains.size(), s.threads, [&](size_t i) { // small files: every thread takes one
						if (chains[i].size() == 1) { encode_chain(in, chains[i], one, packed[i], progress); }
					});
						for (size_t i = 0; i < chains.size(); ++i) { // large files: all threads together
								if (chains[i].size() > 1) { encode_chain(in, chains[i], s, packed[i], progress); }
						}
				}
				else if (const std::vector<data_piece> pieces = split_into_chunks(in, s, progress); s.mode == pack_mode::Fast) {
					packed.resize(
					  pieces.size()
					); // fast mode does not look for distant repeats, so there every chunk stands alone
					in_parallel(pieces.size(), s.threads,
					  [&](size_t i) { encode_chain(in, std::span(pieces).subspan(i, 1), s, packed[i], progress); });
				}
				else { encode_chain(in, pieces, s, packed.emplace_back(), progress); }
			buffer out;
			out.reserve(std::transform_reduce(packed.begin(), packed.end(), size_t { 0 }, std::plus {},
			  [](const buffer& part) { return part.size(); }));
				for (const buffer& part : packed) { append(out, part); }
			return out;
		}

		// Packs data of any size block by block, so it does not have to fit in memory. The settings have to be checked before.
		//   get(place, size)  returns expected<data_view>: this part of the data, valid until the next call
		//   write(view)       takes the next bytes of the result, returns expected<void>
		template<class Get, class Write>
		expected<void> encode_blocks(const std::uint64_t size, const Get& get, encode_settings s, const data_layout& layout,
		  const Write& write, const progress_function& follow = {}) {
			progress_counter progress(follow, size);
				if (s.chunk == 0) { s.chunk = default_chunk(s.mode); }
			const std::uint64_t block = std::clamp<size_t>(s.block, s.chunk, max_block) / border * border;
			buffer header(magic.begin(), magic.end());
			put(header, layout.folder ? ContentFolder : ContentPlain, 1);
			put(header, size, 8);
			expected<void> written = write(data_view(header));
			std::vector<std::uint64_t> files; // the ones in this block
				for (std::uint64_t start = 0; written && start < size; start += block) {
					const std::uint64_t end = std::min(size, start + block);
					files.clear();
						if (!layout.files.empty()) {
							files.push_back(0);
								for (auto file = std::ranges::upper_bound(layout.files, start);
								  file != layout.files.end() && *file < end; ++file) {
									files.push_back(*file - start);
								}
						}
					progress.add();
						if (progress.stopped()) { break; }
					expected<data_view> data = get(start, static_cast<size_t>(end - start));
						if (!data) { return pass(data); }
					const buffer packed = encode_block(*data, s, files, progress);
						if (progress.stopped()) { break; }
					written = write(data_view(packed));
				}
				if (written) { progress.add(); } // so that the last call says that everything is done
				if (progress.stopped()) { return fail(error_code::Cancelled); }
			return written;
		}

		inline expected<void> check_settings(const encode_settings& s) {
				if (s.mode > pack_mode::MaxNum) { return fail(error_code::InvalidArgument, "there is no such mode"); }
				if (s.unit < 1 || s.unit > max_unit) {
					return fail(error_code::InvalidArgument, fmt::format("the unit should be from 1 to {}", max_unit));
				}
				if (s.chunk != 0 && (s.chunk < min_chunk || s.chunk > max_chunk)) {
					return fail(error_code::InvalidArgument,
					  fmt::format("the chunk should be from {} to {} bytes", min_chunk, max_chunk));
				}
				if (s.block < min_block || s.block > max_block) {
					return fail(error_code::InvalidArgument,
					  fmt::format("the block should be from {} to {} bytes", min_block, max_block));
				}
				if (s.filter && *s.filter != filter_type::None && *s.filter != filter_type::X86 &&
					*s.filter != filter_type::Arm64 && *s.filter != filter_type::Delta) {
					return fail(error_code::InvalidArgument, "only the filters None, X86, Arm64 and Delta can be forced");
				}
			return {};
		}

	} // namespace detail

	/// @brief Packs data in memory.
	/// @param data The data to pack.
	/// @param settings Settings of packing.
	/// @return The packed data for qoc::decode, or error_code::InvalidArgument when a setting is outside its limits.
	/// @ingroup qoc_encode
	[[nodiscard]] inline expected<buffer> encode(const data_view data, const encode_settings& settings = {}) {
		expected<void> correct = detail::check_settings(settings);
			if (!correct) { return detail::pass(correct); }
		buffer out;
		const auto get = [&](const std::uint64_t place, const std::size_t size) {
			return expected<data_view>(data.subspan(static_cast<std::size_t>(place), size));
		};
		const auto write = [&](const data_view part) {
			detail::append(out, part);
			return expected<void>();
		};
		expected<void> done = detail::encode_blocks(data.size(), get, settings, {}, write);
			if (!done) { return detail::pass(done); }
		return out;
	}

} // namespace qoc

#endif // _QOC_ENCODE_HPP_
