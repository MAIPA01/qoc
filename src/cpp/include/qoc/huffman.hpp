/*
 * qoc - Quite OK Compression
 *
 * Licensed under the BSD 3-Clause License with Attribution Requirement.
 * See the LICENSE file for details: https://github.com/MAIPA01/qoc/blob/main/LICENSE
 *
 * Copyright (c) 2026, Patryk Antosik (MAIPA01)
 */

// Huffman codes: making bytes shorter
//
// IDEA
//   A plain byte always takes 8 bits. But if some bytes are much more frequent than others, it pays
//   to give the frequent ones short codes and the rare ones long codes. Example for "AAAABBCD":
//
//        A  0         4 times 1 bit
//        B  10        2 times 2 bits
//        C  110       once    3 bits
//        D  111       once    3 bits       14 bits in total instead of 64
//
//   No code is the beginning of another one, so it is clear where one ends and the next starts.
//   Our codes have 1 to 11 bits.
//
// WHAT HAS TO BE STORED
//   Only the lengths of the codes. The codes follow from them: sort the bytes from the shortest
//   code to the longest, and bytes with equal lengths by value. The codes are consecutive numbers.
//
// READING A BYTE
//   A table has 2048 = 2^11 places, one for every combination of 11 bits. In the same order as
//   above, each byte gets the next 2^(11 - length) places. In the example:
//
//        A  0...1023     B  1024...1535     C  1536...1791     D  1792...2047
//
//   We look at the next 11 bits as a number. The place with this number tells which byte it is and
//   how many bits it really took. We move on by that many. Bits are read from the highest in a byte.
//
// FOUR PARTS
//   A portion is divided into 4 pieces, each with bits of its own. The processor can then read them
//   at the same time instead of waiting to learn where the next code starts. A portion shorter than
//   1024 bytes is a single piece, because it is quick to read anyway and this way it takes less space.
//
// IN THE FILE
//   the size of the data (see put_short), then portions of 65536 bytes of data (the last one is shorter).
//   Every portion has its own codes and starts with a byte that tells its kind:
//
//     0  unchanged:  the bytes themselves
//     1  one byte:   this byte, repeated for the whole portion
//     2  Huffman:    a map in two steps. Bytes are taken in groups of 8: 0-7, 8-15 and so on.
//                      4 bytes: bit g%8 of byte g/8 tells whether group g has any byte that occurs
//                      1 byte for each such group: bit k tells whether its byte number k occurs
//                    the code length of every byte that occurs, 4 bits each (low half first)
//                    the sizes of the four parts (2 bytes each), then the parts;
//                      a portion shorter than 1024 bytes has one part and no sizes

#pragma once
#ifndef _QOC_HUFFMAN_HPP_
#define _QOC_HUFFMAN_HPP_

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <queue>
#include <span>
#include <utility>
#include <vector>

#include <qoc/bytes.hpp>

namespace qoc::detail::huffman {

	inline constexpr size_t longest		  = 11; // the longest code, in bits
	inline constexpr size_t places		  = 1u << longest;
	inline constexpr size_t portion_size  = 65536;
	inline constexpr size_t short_portion = 1024; // shorter ones have one part instead of four

	enum portion_kind : byte_t { PortionUnchanged, PortionOneByte, PortionShortened };

	using byte_counts  = std::array<std::uint32_t, 256>;
	using code_lengths = std::array<byte_t, 256>; // 0: the byte does not occur

	// Where a part starts: `n` bytes are divided into 4 equal pieces, the last ones may be shorter.
	constexpr size_t part_start(size_t n, size_t part) { return std::min(n, (n + 3) / 4 * part); }

	// Chooses the code lengths. Takes the two rarest bytes and joins them into a pair, then again the two
	// rarest (a pair counts as one byte) and so on. Every join makes the codes inside it 1 bit longer.
	inline code_lengths choose_lengths(byte_counts counts) {
		struct node_t {
			std::uint64_t count;
			size_t number; // 0-255 are bytes, the rest are pairs

			bool operator>(const node_t& other) const { return std::pair(count, number) > std::pair(other.count, other.number); }
		};

			while (true) {
				std::priority_queue<node_t, std::vector<node_t>, std::greater<>> nodes;
					for (size_t b = 0; b < 256; ++b) {
							if (counts[b] > 0) { nodes.push({ counts[b], b }); }
					}
				std::array<size_t, 512> parent {};
				size_t next = 256;
					while (nodes.size() > 1) {
						const node_t a = nodes.top();
						nodes.pop();
						const node_t b = nodes.top();
						nodes.pop();
						parent[a.number] = parent[b.number] = next;
						nodes.push({ a.count + b.count, next++ });
					}
				std::array<size_t, 512> depth {};
					for (size_t i = next - 1; i-- > 256;) { depth[i] = depth[parent[i]] + 1; }
				code_lengths lengths {};
				size_t most = 0;
					for (size_t b = 0; b < 256; ++b) {
							if (counts[b] > 0) {
								most	   = std::max(most, depth[b] = depth[parent[b]] + 1),
								lengths[b] = static_cast<byte_t>(depth[b]);
							}
					}
					if (most <= longest) { return lengths; }
					for (auto& count : counts) {
						count = (count + 1) / 2; // too long: make the counts more even and try again
					}
			}
	}

	// Hands out places in the table: give(byte, first place, number of places). Returns how many were given.
	inline size_t share_out(const code_lengths& lengths, auto&& give) {
		std::array<size_t, longest + 2> start {}; // start[l]: the first place for codes of length l
			for (const byte_t length : lengths) {
					if (length > 0) { start[length + 1u] += places >> length; }
			}
			for (size_t l = 1; l < start.size(); ++l) { start[l] += start[l - 1]; }
			if (start.back() != places) { return start.back(); }
			for (size_t b = 0; b < 256; ++b) {
					if (const size_t length = lengths[b]; length > 0) {
						give(b, start[length], places >> length), start[length] += places >> length;
					}
			}
		return places;
	}

	inline void pack_portion(data_view in, buffer& out) {
		byte_counts counts {};
			for (const byte_t b : in) { ++counts[b]; }
			if (counts[in[0]] == in.size()) {
				put(out, PortionOneByte, 1);
				put(out, in[0], 1);
				return;
			}

		const code_lengths lengths = choose_lengths(counts);
		std::array<std::uint32_t, 256> code;
		share_out(lengths,
		  [&](size_t b, size_t place, size_t) { code[b] = static_cast<std::uint32_t>(place >> (longest - lengths[b])); });

		buffer body(4, 0);
			for (size_t group = 0; group < 32; ++group) {
				size_t present = 0;
					for (size_t k = 0; k < 8; ++k) { present |= size_t { lengths[8 * group + k] > 0 } << k; }
					if (present == 0) { continue; }
				body[group / 8] |= static_cast<byte_t>(1u << group % 8);
				body.push_back(static_cast<byte_t>(present));
			}
		size_t number = 0;
			for (size_t b = 0; b < 256; ++b) {
					if (lengths[b] == 0) { continue; }
					if (number++ % 2 == 0) { body.push_back(lengths[b]); }
					else { body.back() |= static_cast<byte_t>(lengths[b] << 4u); }
			}
		const size_t sizes = body.size();
		const size_t parts = in.size() < short_portion ? 1 : 4;
			if (parts == 4) { body.resize(sizes + 8); }
			for (size_t part = 0; part < parts; ++part) {
				const size_t before = body.size();
				std::uint64_t bits	= 0; // bits waiting to be written
				size_t waiting		= 0;
				const size_t start = part_start(in.size(), part), end = parts == 1 ? in.size() : part_start(in.size(), part + 1);
					for (const byte_t b : in.subspan(start, end - start)) {
						bits = bits << lengths[b] | code[b];
							for (waiting += lengths[b]; waiting >= 8; waiting -= 8) {
								body.push_back(static_cast<byte_t>(bits >> (waiting - 8)));
							}
					}
					if (waiting > 0) { body.push_back(static_cast<byte_t>(bits << (8 - waiting))); }
					if (parts == 4) { store(&body[sizes + 2 * part], static_cast<std::uint16_t>(body.size() - before)); }
			}

		const bool shorter = body.size() < in.size();
		put(out, shorter ? PortionShortened : PortionUnchanged, 1);
		append(out, shorter ? data_view(body) : in);
	}

	inline bool unpack_portion(byte_reader& in, std::span<byte_t> out) {
		const size_t kind = in.byte();
			if (kind == PortionOneByte) {
				std::ranges::fill(out, static_cast<byte_t>(in.byte()));
				return !in.failed;
			}
			if (kind == PortionUnchanged) {
				std::ranges::copy(in.take(out.size()), out.begin());
				return !in.failed;
			}
			if (kind != PortionShortened) { return false; }

		const size_t groups = in.number(4);
		std::array<size_t, 32> present {};
			for (size_t group = 0; group < 32; ++group) {
					if ((groups >> group & 1u) != 0) { present[group] = in.byte(); }
			}
		code_lengths lengths {};
		size_t pair = 0, number = 0;
			for (size_t b = 0; b < 256; ++b) {
					if ((present[b / 8] >> (b % 8) & 1u) == 0) { continue; }
				pair	   = number++ % 2 == 0 ? in.byte() : pair >> 4u;
				lengths[b] = static_cast<byte_t>(pair & 15u);
					if (lengths[b] == 0 || lengths[b] > longest) { return false; }
			}

		struct place_t {
			byte_t length, byte;
		};

		std::array<place_t, places> table;
			if (share_out(lengths, [&](size_t b, size_t place, size_t count) {
					std::fill_n(&table[place], count, place_t { lengths[b], static_cast<byte_t>(b) });
				}) != places) {
				return false;
			}

		// Reads one code. Past the end there are only zeros.
		auto read_one = [&](data_view bits, size_t& read) {
			size_t next = 0;
				for (size_t k = 0; k < 3; ++k) {
					next = next << 8u | (read / 8 + k < bits.size() ? size_t { bits[read / 8 + k] } : 0);
				}
			const place_t place = table[next >> (24 - longest - read % 8) & (places - 1)];
			read += place.length;
			return static_cast<byte_t>(place.byte);
		};
			if (out.size() < short_portion) {
				size_t read			 = 0;
				const data_view bits = in.rest();
					for (byte_t& to : out) { to = read_one(bits, read); }
				in.take((read + 7) / 8);
				return !in.failed;
			}

		std::array<size_t, 4> sizes, read {}; // read: how many bits of each part have been read
			for (auto& size : sizes) { size = in.number(2); }
		std::array<data_view, 4> bits;
			for (size_t part = 0; part < 4; ++part) { bits[part] = in.take(sizes[part]); }
			if (in.failed) { return false; }

		// The fast way first: 5 codes at a time from each part, because 5 * 11 bits always fit in 8 bytes.
		const size_t count		  = out.size() - part_start(out.size(), 3),
					 quarter	  = part_start(out.size(), 1); // the last part is the shortest
		constexpr size_t together = 5;
		size_t done				  = 0;
			while (true) {
				size_t rounds = (count - done) / together; // this many rounds certainly stay inside the data
					for (size_t part = 0; part < 4; ++part) {
						rounds =
						  std::min(rounds, sizes[part] < read[part] / 8 + 8 ? 0 : (sizes[part] - read[part] / 8 - 8) / 7 + 1);
					}
					if (rounds == 0) { break; }
				auto [read0, read1, read2, read3] = read;
					for (; rounds > 0; --rounds, done += together) {
						auto next = [&](size_t part, size_t at) { return load_big(bits[part].data() + at / 8) << at % 8; };
						std::uint64_t bits0 = next(0, read0), bits1 = next(1, read1), bits2 = next(2, read2),
									  bits3 = next(3, read3);
						byte_t* to			= &out[done];
						auto step			= [&](std::uint64_t& now, size_t& at, size_t offset) {
							const place_t place = table[now >> (64 - longest)];
							to[offset]			= place.byte;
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
				read = { read0, read1, read2, read3 };
			}
			// The rest one code at a time.
			for (size_t part = 0; part < 4; ++part) {
				const size_t end = part_start(out.size(), part + 1);
					for (size_t i = part_start(out.size(), part) + done; i < end; ++i) {
						out[i] = read_one(bits[part], read[part]);
					}
					if ((read[part] + 7) / 8 != sizes[part]) {
						return false; // everything has to be used up
					}
			}
		return true;
	}

	inline void pack(data_view in, buffer& out) {
		put_short(out, in.size());
			for (size_t i = 0; i < in.size(); i += portion_size) {
				pack_portion(in.subspan(i, std::min(portion_size, in.size() - i)), out);
			}
	}

	// Leaves `spare` zeros after the unpacked data, so that reading blocks can take bytes without checking.
	inline constexpr size_t spare = 64;

	inline bool unpack(byte_reader& in, buffer& out, size_t max_size) {
		const size_t size = in.short_number();
			if (in.failed || size > max_size) { return false; }
		out.resize(size + spare);
		std::fill_n(out.begin() + static_cast<std::ptrdiff_t>(size), spare, byte_t { 0 });
			for (size_t i = 0; i < size; i += portion_size) {
					if (!unpack_portion(in, std::span(out).subspan(i, std::min(portion_size, size - i)))) { return false; }
			}
		return true;
	}

} // namespace qoc::detail::huffman

#endif // _QOC_HUFFMAN_HPP_
