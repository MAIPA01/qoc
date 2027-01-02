/*
 * qoc - Quite OK Compression
 *
 * Licensed under the BSD 3-Clause License with Attribution Requirement.
 * See the LICENSE file for details: https://github.com/MAIPA01/qoc/blob/main/LICENSE
 *
 * Copyright (c) 2026, Patryk Antosik (MAIPA01)
 */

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
// Packing is in encode.hpp:             qoc::encode(data, settings)
// Folders are in folder.hpp. A folder is plain data too: a list of files and their contents.

#pragma once
#ifndef _QOC_DECODE_HPP_
#define _QOC_DECODE_HPP_

#include <qoc/bytes.hpp>
#include <qoc/error.hpp>
#include <qoc/huffman.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <functional>
#include <mutex>
#include <span>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace qoc {

	/**
	 * @defgroup qoc_decode decode
	 * @ingroup qoc
	 * @brief The format and unpacking of data in memory (<qoc/decode.hpp>).
	 * @{
	 */

	/// @brief Version of the format. A file made by this version can be read by every later one.
	inline constexpr int format_version	   = 1;
	/// @brief The largest unit, in bytes.
	inline constexpr std::size_t max_unit  = 255;
	/// @brief The largest chunk, in bytes.
	inline constexpr std::size_t max_chunk = 64u << 20u;
	/// @brief The smallest block that can be chosen, in bytes, see encode_settings::block.
	inline constexpr std::size_t min_block = 1u << 20u;
	/// @brief The largest block: linked chunks hold at most this much data together, so unpacking never needs more memory.
	inline constexpr std::size_t max_block = 256u << 20u;

	/// @brief A change made to the data before packing, undone after unpacking. It is only an operation on bytes.
	enum class filter_type : std::uint8_t {
		None		 = 0, ///< no change
		X86			 = 1, ///< distances of jumps in x86 programs become positions
		Delta		 = 2, ///< differences to the byte `step` bytes back, the same places of all records side by side
		UnitByte	 = 3, ///< one byte of a unit is subtracted from the two next to it, for example in RGB pixels
		UnitByteStep = 4, ///< UnitByte, and then differences to the unit `step` units back
		Predict16	 = 5, ///< errors of guessing 16-bit numbers from the two before them, for example in sound
		Arm64		 = 6, ///< the same as X86, for 64-bit ARM programs
		Parts		 = 7, ///< the same parts of all blocks side by side, for example in textures
		MinNum		 = None,
		MaxNum		 = Parts,
	};

	/// @brief A function that follows long work: how many bytes are done, and of how many. Return false to stop the work, which then
	/// ends with error_code::Cancelled. If everything goes well, the last call has done == total.
	/// @details Only the thread that called qoc calls it, so it may use windows and other objects of that thread. It should be
	/// quick, because it may be called thousands of times.
	using progress_function = std::function<bool(std::uint64_t done, std::uint64_t total)>;

	/// @brief Name of the filter, "UNKNOWN" for a value that is not defined.
	[[nodiscard]] constexpr std::string_view to_string(const filter_type filter) noexcept {
			switch (filter) {
			case filter_type::None:			return "None";
			case filter_type::X86:			return "X86";
			case filter_type::Delta:		return "Delta";
			case filter_type::UnitByte:		return "UnitByte";
			case filter_type::UnitByteStep: return "UnitByteStep";
			case filter_type::Predict16:	return "Predict16";
			case filter_type::Arm64:		return "Arm64";
			case filter_type::Parts:		return "Parts";
			}
		return "UNKNOWN";
	}

	/// @}

	namespace detail {

		inline constexpr std::string_view magic = "qoc";
		inline constexpr size_t header_size = 12, chunk_header_size = 18;

		enum tag_type : byte_t { TagData = 0b0000'0000, TagCopy2 = 0b0100'0000, TagDiff = 0b0110'0000, TagCopy = 0b1000'0000 };

		// The kinds of parts of blocks. Each has its own stream, and distances even one for every byte.
		// A DATA is hardly ever followed by another DATA, so the next first byte is easier to guess and has its own stream too.
		enum stream_part : byte_t {
			PartTags		  = 0,
			PartTagsAfterData = 1,
			PartExtra		  = 2,
			PartDifferences	  = 3,
			PartDistance1	  = 4,
			PartDistance2	  = 5,	// 2 streams
			PartDistance4	  = 7,	// 4 streams
			PartFresh		  = 11, // fresh_kinds streams
			PartCount		  = 12
		};

		// How many bytes does the distance in a COPY with this kk take?
		inline constexpr std::array<size_t, 4> distance_bytes { 0, 1, 2, 4 };

		// The stream for byte number `i` of that distance, starting with the lowest.
		constexpr stream_part distance_part(size_t kk, size_t i) {
			return stream_part((kk == 1 ? PartDistance1 : kk == 2 ? PartDistance2 : PartDistance4) + i);
		}

		// New units of DATA go either to one stream or to 16. In that case the stream is chosen by the byte at the
		// same place of the previous unit, more precisely by its 4 high bits: neighbouring pixels and sound samples
		// are similar, so each stream holds bytes close to each other, and they get shorter.
		inline constexpr size_t fresh_kinds = 16;

		constexpr size_t kind_of(byte_t neighbour) { return neighbour >> 4u; }

		inline constexpr size_t max_data	   = 64;
		inline constexpr size_t max_count	   = 287; // COPY, COPY2: 32 + extra
		inline constexpr size_t max_diff_count = 271; // DIFF: 16 + extra
		inline constexpr size_t max_distance   = ~std::uint32_t { 0 };

		// The settings of one chunk, stored in its header.
		// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding): in the order of the format, there is one for every chunk
		struct chunk_settings {
			size_t unit		   = 1;
			filter_type filter = filter_type::None;
			size_t step =
			  1; // in units; with the delta filter a unit is always 1 byte; Parts: which bytes of a block start a part
			size_t phase =
			  0; // UnitByte: which byte of a unit we subtract; Predict16: the byte at which the numbers start; Parts: see parts_block
			bool split_fresh							 = false; // new units in 16 streams, see kind_of
			bool linked									 = false; // may copy from earlier chunks
			bool operator==(const chunk_settings&) const = default;
		};

		// The x86 filter. In programs, jumps and references to data give the distance to their target, so those
		// from different places to the same target hold different numbers. Once the position is added, they all
		// name the same place and COPY can copy them. The filter hardly ever touches other data, because
		// it only changes numbers whose highest byte is 00 or FF.
		//
		// How many bytes of the instruction come before the distance? 0: it is not such an instruction.
		constexpr byte_t x86_opcode(byte_t a, byte_t b, byte_t c) {
			const auto is		   = [](const bool condition) { return static_cast<unsigned>(condition); };
			const unsigned jump	   = is((a & 0xFEu) == 0xE8u);				   // E8 and E9: call and jump
			const unsigned jump_if = is(a == 0x0F) & is((b & 0xF0u) == 0x80u); // 0F 80 to 0F 8F: conditional jump
			const unsigned known =
			  is(b == 0x8B) | is(b == 0x8D) | is(b == 0x89) | is(b == 0x3B) | is(b == 0x03); // mov, lea, mov, cmp, add
			const unsigned address =
			  is((a & 0xF8u) == 0x48u) & known & is((c & 0xC7u) == 0x05u); // 48 to 4F: an instruction on data at an address
			return static_cast<byte_t>(jump | jump_if << 1u | address * 3u);
		}

		inline void x86_filter(std::span<byte_t> data, bool forward) {
			// First the result of x86_opcode for 64 places in a row. This simple loop without `if` lets the compiler
			// work on many bytes at once. Then we only visit the places where the result is not zero.
			constexpr size_t block = 64;
			std::array<byte_t, block> found;
			const size_t end = data.size() < 7 ? 0 : data.size() - 6; // the instruction and the number have to fit
			size_t next		 = 0;									  // places before this one are done
				for (size_t start = 0; start < end; start += block) {
					const size_t count = std::min(block, end - start);
					const byte_t* code = &data[start];
						for (size_t k = 0; k < count; ++k) { found[k] = x86_opcode(code[k], code[k + 1], code[k + 2]); }
						for (size_t group = 0; group < count; group += 8) {
							auto marks = load<std::uint64_t>(&found[group]);
								if (count - group < 8) { marks &= (std::uint64_t { 1 } << 8 * (count - group)) - 1; }
								for (; marks != 0;
								  marks &= ~(std::uint64_t { 255 } << static_cast<unsigned>(std::countr_zero(marks)) / 8 * 8)) {
									const size_t k = group + static_cast<size_t>(std::countr_zero(marks)) / 8;
										if (start + k < next) { continue; }
									const size_t i				= start + k + found[k];
									const auto jump				= load<std::uint32_t>(&data[i]);
									const auto position			= static_cast<std::uint32_t>(i);
									const std::uint32_t changed = (forward ? jump + position : jump - position) & 0x01FF'FFFFu;
										// The highest byte must always be 00 or FF, so we repeat bit 24 in it.
										if (jump >> 24u == 0x00 || jump >> 24u == 0xFF) {
											store(&data[i], (changed ^ 0x0100'0000u) - 0x0100'0000u);
										}
									next = i + 4; // always, so that both directions hit the same places
								}
						}
				}
		}

		// The same for 64-bit ARM programs. Every instruction there has 4 bytes. Two of them hold the distance to
		// their target: BL (a call) counts it in instructions, ADRP (an address) in pages of 4096 bytes.
		inline void arm64_filter(std::span<byte_t> data, bool forward) {
				for (size_t i = 0; i + 4 <= data.size(); i += 4) {
					const auto code = load<std::uint32_t>(&data[i]);
						if (code >> 26u == 0b100101) { // BL: the distance is in the low 26 bits
							const auto there = static_cast<std::uint32_t>(i / 4);
							store(&data[i], (code & 0xFC00'0000u) | ((forward ? code + there : code - there) & 0x03FF'FFFFu));
						}
						else if ((code & 0x9F00'0000) ==
								 0x9000'0000) { // ADRP: 2 low bits of the distance are in bits 29-30, 19 high ones in bits 5-23
							const auto page				 = static_cast<std::uint32_t>(i / 4096);
							const std::uint32_t distance = (code >> 29u & 3u) | (code >> 5u & 0x7FFFFu) << 2u,
												changed	 = forward ? distance + page : distance - page;
							store(&data[i], (code & 0x9F00'001Fu) | (changed & 3u) << 29u | (changed >> 2u & 0x7FFFFu) << 5u);
						}
				}
		}

		// The unit byte filter. Subtracts the chosen byte of every unit from the two bytes next to it. When these
		// bytes change together, small numbers are left. Works for units of 3 and 4 bytes (with 4, one byte
		// stays unchanged). It helps with RGB pixels, for example.
		inline void unit_byte_filter(std::span<byte_t> data, size_t unit, size_t chosen, bool forward) {
				for (size_t i = 0; i + unit <= data.size(); i += unit) {
						for (const size_t other : { (chosen + 1) % unit, (chosen + unit - 1) % unit }) {
							data[i + other] += static_cast<byte_t>(forward ? -data[i + chosen] : data[i + chosen]);
						}
				}
		}

		// Subtracts from every byte the one `distance` bytes back. The second stage of the UnitByteStep filter.
		inline void step_filter(std::span<byte_t> data, size_t distance, bool forward) {
				if (forward) {
						for (size_t i = data.size(); i-- > distance;) { data[i] -= data[i - distance]; }
				}
				else {
						for (size_t i = distance; i < data.size(); ++i) { data[i] += data[i - distance]; }
				}
		}

		// The prediction filter. The data is 16-bit numbers. It guesses that a number changes the same way as last time:
		// number = 2 * previous - the one before, and keeps only the error. `step` is an even distance
		// in bytes to the previous number of the same sequence, because sequences may be interleaved.
		// It helps with sound, for example: 2 for mono, 4 for stereo.
		inline void predict16_filter(std::span<byte_t> data, size_t step, size_t phase, bool forward) {
			auto read	= [&](size_t i) { return static_cast<unsigned>(load<std::uint16_t>(&data[i])); };
			auto change = [&](size_t i) {
				const unsigned guess  = i >= phase + 2 * step ? 2 * read(i - step) - read(i - 2 * step) :
										i >= phase + step	  ? read(i - step) :
																0;
				const unsigned sample = forward ? read(i) - guess : read(i) + guess;
				store(&data[i], static_cast<std::uint16_t>(sample));
			};
				if (data.size() < phase + 2) { return; }
			const size_t samples = (data.size() - phase) / 2;
				if (forward) {
						for (size_t k = samples; k-- > 0;) { change(phase + 2 * k); }
				}
				else {
						for (size_t k = 0; k < samples; ++k) { change(phase + 2 * k); }
				}
		}

		// The delta filter. For tables, sound and other data where the same layout repeats every `step`
		// bytes. Replaces every byte with its difference to the byte `step` bytes back, and then puts all
		// the first bytes of the records side by side, then all the second ones and so on.
		//   records  10 5 | 11 5 | 12 6     differences  10 5 | 1 0 | 1 1     result  10 1 1  5 0 1
		inline void delta_inverse(std::span<byte_t> data, size_t step) {
			const buffer in(data.begin(), data.end());
			size_t from = 0;
				for (size_t column = 0; column < step; ++column) {
					byte_t value = 0;
						for (size_t i = column; i < data.size(); i += step) {
							data[i] = value = static_cast<byte_t>(value + in[from++]);
						}
				}
		}

		// Runs job(0), job(1), ... job(count - 1), sharing them among threads. The first exception reaches the caller when all
		// threads are done, and jobs that nobody started yet are left out.
		template<class Job>
		void in_parallel(const size_t count, unsigned threads, const Job& job) {
				if (threads == 0) { threads = std::max(1u, std::thread::hardware_concurrency()); }
			std::atomic<size_t> next = 0;
			std::exception_ptr first_error;
			std::mutex lock;
			const auto work = [&] {
				_QOC_TRY {
						for (size_t i = next++; i < count; i = next++) { job(i); }
				}
				_QOC_CATCH_ALL {
					const std::scoped_lock guard(lock);
						if (!first_error) { first_error = std::current_exception(); }
					next = count;
				}
			};
			std::vector<std::thread> helpers;
			_QOC_TRY {
					for (size_t i = 1; i < std::min<size_t>(threads, count); ++i) { helpers.emplace_back(work); }
			}
			_QOC_CATCH_ALL {} // the system gives no more threads: the ones we have do the work
			work();
				for (std::thread& helper : helpers) { helper.join(); }
				if (first_error) { std::rethrow_exception(first_error); }
		}

		// The same for jobs that return expected<void>. Returns the first error.
		template<class Job>
		expected<void> try_in_parallel(const size_t count, const unsigned threads, const Job& job) {
			expected<void> result;
			std::atomic<bool> ok = true;
			std::mutex lock;
			in_parallel(count, threads, [&](const size_t i) {
				if (!ok) { return; }
			expected<void> done = job(i);
				if (done) { return; }
			const std::scoped_lock guard(lock);
				if (ok.exchange(false)) { result = std::move(done); }
			});
			return result;
		}

		// Counts finished bytes and tells the function of the user about them. Any thread may count, but only the thread that made
		// this object calls the function.
		class progress_counter {
		public:
			progress_counter(const progress_function& function, const std::uint64_t total)
				: _function(function ? &function : nullptr), _total(total) {}

			// Call also without new bytes before long work, so that the user can stop it.
			void add(const std::uint64_t bytes = 0) {
					if (_function == nullptr) { return; }
				const std::uint64_t done = _done += bytes;
					if (std::this_thread::get_id() == _owner && !_stopped && !(*_function)(done, _total)) { _stopped = true; }
			}

			// After that the results do not matter anymore, so the work that is left is skipped.
			bool stopped() const { return _stopped; }

		private:
			const progress_function* _function;
			std::uint64_t _total;
			std::thread::id _owner			 = std::this_thread::get_id();
			std::atomic<std::uint64_t> _done = 0;
			std::atomic<bool> _stopped		 = false;
		};

		// Calls a function at the end of a scope, also when an exception leaves it.
		template<class Function>
		struct at_exit {
			Function function;

			explicit at_exit(Function given) : function(std::move(given)) {}

			at_exit(const at_exit&)			   = delete;
			at_exit& operator=(const at_exit&) = delete;
			at_exit(at_exit&&)				   = delete;
			at_exit& operator=(at_exit&&)	   = delete;

			~at_exit() { function(); } // NOLINT(bugprone-exception-escape): the functions only store and remove, no exceptions
		};

		// How many bytes of each chunk are restored? This way a thread that needs data from an earlier
		// chunk knows whether it has to wait for another thread.
		class chunk_progress {
		public:
			explicit chunk_progress(size_t chunks) : _done(chunks) {}

			void set(size_t chunk, size_t bytes) { _done[chunk].store(bytes, std::memory_order_release); }

			void wait_for(size_t chunk, size_t bytes) const {
					while (_done[chunk].load(std::memory_order_acquire) < bytes) { std::this_thread::yield(); }
			}

		private:
			std::vector<std::atomic<size_t>> _done;
		};

		// Copies `bytes` bytes that lie `back` bytes before `target`. The copy may overlap itself.
		// `room`: how many bytes from `target` on may be overwritten. If there is room, we always copy 16 bytes
		// at a time, which is faster than minding the exact length; the next blocks overwrite the excess anyway.
		inline void copy_back(byte_t* target, size_t back, size_t bytes, size_t room) {
			const byte_t* source = target - back;
				if (back >= 16 && bytes + 32 <= room) {
					std::memcpy(target, source, 16); // most copies have up to 32 bytes, so this is usually all
					std::memcpy(target + 16, source + 16, 16);
						for (size_t i = 32; i < bytes; i += 16) { std::memcpy(target + i, source + i, 16); }
				}
				else if (back >= bytes) { std::memcpy(target, source, bytes); }
				else if (back == 1) { std::memset(target, *source, bytes); }
				else {
						for (size_t i = 0; i < bytes; ++i) { target[i] = source[i]; }
				}
		}

		// The same as the loop in DIFF, but 16 bytes at a time. Writes up to 15 bytes too many.
		inline void add_differences(byte_t* target, const byte_t* source, const byte_t* packed, size_t bytes) {
				for (size_t i = 0; i < bytes; i += 16) {
					std::array<byte_t, 8> pairs;
					std::array<byte_t, 16> low;
					std::memcpy(pairs.data(), packed + i / 2, 8);
					std::memcpy(low.data(), source + i, 16);
						for (size_t k = 0; k < 8; ++k) {
							low[2 * k] += (pairs[k] & 15u) - 8, low[2 * k + 1] += (pairs[k] >> 4u) - 8;
						}
					std::memcpy(target + i, low.data(), 16);
				}
		}

		// The streams of one chunk after unpacking. Each is followed by huffman::spare zeros.
		struct stream_set {
			std::array<buffer, PartFresh + fresh_kinds> bytes;
			std::vector<std::uint16_t> distance2; // distances put together from separate streams
			std::vector<std::uint32_t> distance4;

			size_t size(size_t part) const { return bytes[part].size() - huffman::spare; }

			const byte_t* at(size_t part) const { return bytes[part].data(); }

			bool unpack(data_view in, size_t chunk_size, bool split_fresh) {
				byte_reader packed(in);
					for (size_t i = 0; i < PartFresh + fresh_kinds; ++i) {
							if (i > PartFresh && !split_fresh) { bytes[i].assign(huffman::spare, 0); }
							else if (!huffman::unpack(packed, bytes[i], 2 * chunk_size)) { return false; }
					}
					if (size(PartDistance2 + 1) != size(PartDistance2)) { return false; }
					for (size_t i = 1; i < 4; ++i) {
							if (size(PartDistance4 + i) != size(PartDistance4)) { return false; }
					}
				distance2.resize(bytes[PartDistance2].size());
				distance4.resize(bytes[PartDistance4].size());
				const byte_t *a = at(PartDistance2), *b = at(PartDistance2 + 1);
					for (size_t i = 0; i < distance2.size(); ++i) {
						distance2[i] =
						  static_cast<std::uint16_t>(static_cast<unsigned>(a[i]) | static_cast<unsigned>(b[i]) << 8u);
					}
				const byte_t *c = at(PartDistance4), *d = at(PartDistance4 + 1), *e = at(PartDistance4 + 2),
							 *f = at(PartDistance4 + 3);
					for (size_t i = 0; i < distance4.size(); ++i) {
						distance4[i] = std::uint32_t { c[i] } | std::uint32_t { d[i] } << 8u | std::uint32_t { e[i] } << 16u |
									   std::uint32_t { f[i] } << 24u;
					}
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
		template<size_t Fixed>
		bool decode_blocks(const stream_set& streams, std::span<byte_t> out, const chunk_settings& c, size_t before,
		  auto&& need_earlier, auto&& ready) {
			const size_t unit  = Fixed ? Fixed : c.unit;
			const size_t end   = out.size() - out.size() % unit;

			// Where we are in the streams. They end together with the chunk, which we check after every group of blocks:
			// within a group we can at most run into the zeros that follow a stream.
			const byte_t *tags = streams.at(PartTags), *tags_after_data = streams.at(PartTagsAfterData),
						 *extra = streams.at(PartExtra), *distance1 = streams.at(PartDistance1);
			const byte_t *const end_tags			  = tags + streams.size(PartTags),
								*const end_after_data = tags_after_data + streams.size(PartTagsAfterData),
								*const end_extra	  = extra + streams.size(PartExtra),
								*const end_distance1  = distance1 + streams.size(PartDistance1);
			const std::uint16_t *distance2			  = streams.distance2.data(), *const end_distance2 =
																					distance2 + streams.size(PartDistance2);
			const std::uint32_t *distance4			  = streams.distance4.data(), *const end_distance4 =
																					distance4 + streams.size(PartDistance4);
			data_view differences(streams.at(PartDifferences), streams.size(PartDifferences));
			std::array<const byte_t*, fresh_kinds> fresh, end_fresh;
				for (size_t k = 0; k < fresh_kinds; ++k) {
					fresh[k] = streams.at(PartFresh + k), end_fresh[k] = fresh[k] + streams.size(PartFresh + k);
				}

			// What to do: take `data` new bytes, then copy `length` bytes that lie `back` bytes earlier.
			struct step_t {
				size_t data, length, back;
				bool diff; // add differences to the copied bytes
			};

			constexpr size_t group = huffman::spare;
			std::array<step_t, group> steps;
			size_t planned		 = 0;					   // how many bytes the blocks read so far cover
			size_t last_distance = 1, second_distance = 1; // the last and the second to last distance of COPY
			bool after_data = false;					   // the previous group ended with DATA

			auto read_step	= [&](step_t& step) {
				size_t tag		   = after_data ? *tags_after_data++ : *tags++;
				const bool is_data = tag < 64;
				const size_t data  = is_data ? (tag + 1) * unit : 0;
				step			   = { data, 0, 0, false };
					if (data > end - planned) { return false; }
				planned += data;
				after_data		  = false;
				const size_t next = *tags_after_data;
					if (is_data && (next < 64 || planned == end)) { // rare: a second DATA or the end of the chunk
						after_data = true;
						return true;
					}
				tags_after_data += is_data;
				tag				  = is_data ? next : tag;

				const size_t kind = tag >> 5u; // 2: COPY2, 3: DIFF, 4-7: COPY with kk from 0 to 3
				size_t distance, count;
					if (kind == 3) {
						distance = tag & 16u ? c.step : 1;
						count	 = (tag & 15u) + 1;
							if (count == 16) { count += *extra++; }
					}
					else {
						count			  = (tag & 31u) + 1;
						const bool longer = count == 32;
						count += longer ? *extra : 0;
						extra += longer;

						// Chosen from a table and not with `?:`, because some compilers would turn that into an `if`.
						distance = std::array<size_t, 6> { second_distance, 0, last_distance, size_t { *distance1 } + 1,
							size_t { *distance2 } + 1, size_t { *distance4 } + 1 }[kind - 2];
						distance1 += kind == 5;
						distance2 += kind == 6;
						distance4 += kind == 7;
						second_distance = std::array { last_distance, second_distance }[kind == 4];
						last_distance	= distance;
					}
				const size_t length = count * unit, back = distance * unit;
					if (length > end - planned || back > before + planned) { return false; }
				step = { data, length, back, kind == 3 };
				prefetch(out.data() + planned - back);
				planned += length;
				return true;
			};

			size_t to		= 0; // this many bytes are finished
			auto take_fresh = [&](size_t bytes) {
				byte_t* target = out.data() + to;
					if (!c.split_fresh) {
							if (std::cmp_greater(bytes, end_fresh[0] - fresh[0])) { return false; }
							// We always copy 16 bytes, because a fixed number is faster, and the next blocks overwrite the excess.
							if (out.size() - to >= bytes + 16) {
								std::memcpy(target, fresh[0], 16);
									for (size_t i = 16; i < bytes; i += 16) { std::memcpy(target + i, fresh[0] + i, 16); }
							}
							else { std::copy_n(fresh[0], bytes, target); }
						fresh[0] += bytes;
					}
					else {
							for (size_t i = 0; i < bytes; ++i) {
								const size_t kind = kind_of(to + i >= unit ? *(target + i - unit) : 0);
									if (fresh[kind] == end_fresh[kind]) { return false; }
								target[i] = *fresh[kind]++;
							}
					}
				to += bytes;
				return true;
			};
			auto copy = [&](const step_t& step) {
				byte_t* target = out.data() + to;
					if (step.back > to) { // reaches into an earlier chunk, so we may have to wait
						need_earlier(step.back - to, step.back > to + step.length ? step.back - to - step.length : 0);
						copy_back(target, step.back, step.length,
						  step.length); // exact, because another thread may still be writing further on
					}
					else { copy_back(target, step.back, step.length, end - to); }
				to += step.length;
			};
			auto apply_diff = [&](const step_t& step) {
				byte_t* target	  = out.data() + to;
				const size_t used = (step.length + 1) / 2;
					if (used > differences.size()) { return false; }
					if (step.back > to) {
						need_earlier(step.back - to, step.back > to + step.length ? step.back - to - step.length : 0);
					}
					if (step.back >= 16 && step.back <= to && end - to >= step.length + 16) {
						add_differences(target, target - step.back, differences.data(), step.length);
					}
					else {
							for (size_t i = 0; i < step.length; ++i) {
								target[i] = static_cast<byte_t>(
								  (target - step.back)[i] + (static_cast<unsigned>(differences[i / 2]) >> (i % 2 * 4) & 15u) - 8
								);
							}
					}
				differences = differences.subspan(used);
				to += step.length;
				return true;
			};

			size_t announced = 0;
				while (planned < end) {
					size_t count = 0;
						while (count < group && planned < end) {
								if (!read_step(steps[count++])) { return false; }
						}
						if (tags > end_tags || tags_after_data > end_after_data || extra > end_extra ||
							distance1 > end_distance1 || distance2 > end_distance2 || distance4 > end_distance4) {
							return false;
						}
						for (const step_t& step : std::span(steps).first(count)) {
								if ((!c.split_fresh || step.data > 0) && !take_fresh(step.data)) { return false; }
								if (step.diff) {
										if (!apply_diff(step)) { return false; }
								}
								else { copy(step); }
						}
						if (to - announced >= 1u << 14u) {
							ready(announced = to); // not too often, because it takes time
						}
				}

			// Everything has to be used up.
			return take_fresh(out.size() - end) && tags == end_tags && tags_after_data == end_after_data && extra == end_extra &&
				   distance1 == end_distance1 && distance2 == end_distance2 && distance4 == end_distance4 &&
				   differences.empty() && fresh == end_fresh;
		}

		// For common units the compiler makes separate, faster code: calls job.operator()<Fixed>().
		inline auto with_unit(size_t unit, auto&& job) {
				switch (unit) {
				case 1:	 return job.template operator()<1>();
				case 2:	 return job.template operator()<2>();
				case 3:	 return job.template operator()<3>();
				case 4:	 return job.template operator()<4>();
				default: return job.template operator()<0>();
				}
		}

#ifdef QOC_DETAIL_MODULE
		// In the module this variable stays in the module's own object file. GCC 16 and MSVC 19.52 cannot build files that
		// import it: a conflict of __cxa_thread_atexit in GCC, no __tlregdtor in MSVC.
		stream_set& module_streams() {
			thread_local stream_set streams;
			return streams;
		}
#endif

		// A thread reuses the same memory for its next chunks. Allocating it anew takes a lot of time.
		inline stream_set& thread_streams() {
#ifdef QOC_DETAIL_MODULE
			return module_streams();
#else
			thread_local stream_set streams;
			return streams;
#endif
		}

		// Restores the data of one chunk, before the filter is undone. Returns false if the content makes no sense.
		//   before             how many bytes of the chain lie in memory right before `out`
		//   need_earlier(a, b)  waits for the bytes of the chain that lie a to b bytes before `out`
		//   ready(n)           announces that n bytes of `out` are finished
		inline bool decode_chunk(data_view in, std::span<byte_t> out, const chunk_settings& c, size_t before, auto&& need_earlier,
		  auto&& ready) {
				if (in.size() == out.size()) {
					std::ranges::copy(in, out.begin());
					return true;
				}
			stream_set& streams = thread_streams();
				if (!streams.unpack(in, out.size(), c.split_fresh)) { return false; }
			return with_unit(c.unit,
			  [&]<size_t Fixed> { return decode_blocks<Fixed>(streams, out, c, before, need_earlier, ready); });
		}

		// Parts: data made of blocks of the same kind, for example a texture (colors and pattern) or an array of numbers
		// (high and low bytes). First come the first parts of all blocks, then all second parts, and so on.
		//   phase = first + 16 * (size of a block - 1), blocks start at the byte `first`
		//   step  = a bit for every byte of a block, lowest first: does a new part start here?
		constexpr size_t parts_block(const chunk_settings& c) { return c.phase / 16 + 1; }

		constexpr size_t parts_first(const chunk_settings& c) { return c.phase % 16; }

		inline void parts_filter(std::span<byte_t> data, const chunk_settings& c, bool forward) {
			const size_t block = parts_block(c), blocks = (data.size() - std::min(data.size(), parts_first(c))) / block;
			const std::span<byte_t> body = data.subspan(std::min(data.size(), parts_first(c)), blocks * block);
			const buffer from(body.begin(), body.end());
			size_t place = 0; // where the current part lies when all of them are together
				for (size_t start = 0, end; start < block; start = end) {
						for (end = start + 1; end < block && (c.step >> end & 1u) == 0;) { ++end; }
					const size_t length = end - start;
					// A length known to the compiler makes the loop many times faster.
					auto move			= [&]<size_t Fixed> {
						const size_t n = Fixed ? Fixed : length;
							for (size_t i = 0; i < blocks; ++i) {
								const size_t apart = i * block + start, together = place + i * n;
									if (forward) { std::memcpy(body.data() + together, from.data() + apart, n); }
									else { std::memcpy(body.data() + apart, from.data() + together, n); }
							}
					};
						switch (length) {
						case 1:	 move.template operator()<1>(); break;
						case 2:	 move.template operator()<2>(); break;
						case 4:	 move.template operator()<4>(); break;
						case 8:	 move.template operator()<8>(); break;
						default: move.template operator()<0>();
						}
					place += blocks * length;
				}
		}

		inline void undo_filter(std::span<byte_t> data, const chunk_settings& c) {
				if (c.filter == filter_type::X86) { x86_filter(data, false); }
				if (c.filter == filter_type::Arm64) { arm64_filter(data, false); }
				if (c.filter == filter_type::Delta) { delta_inverse(data, c.step); }
				if (c.filter == filter_type::UnitByteStep) { step_filter(data, c.step * c.unit, false); }
				if (c.filter == filter_type::UnitByte || c.filter == filter_type::UnitByteStep) {
					unit_byte_filter(data, c.unit, c.phase, false);
				}
				if (c.filter == filter_type::Predict16) { predict16_filter(data, c.step, c.phase, false); }
				if (c.filter == filter_type::Parts) { parts_filter(data, c, false); }
		}

		// What does the file hold? Stored in the header right after "qoc".
		enum content_type : byte_t { ContentPlain = 0, ContentFolder = 1, ContentEncrypted = 2 };

		// A file encrypted with a password has a header of its own. Its description and the encryption are in crypt.hpp.
		inline constexpr size_t encrypted_header_size = 36;

		constexpr std::uint64_t encrypted_size(std::uint64_t inside) { // `inside`: the size of the file inside
			return encrypted_header_size + inside + 16 * ((inside >> 20u) + (inside % (1u << 20u) != 0 ? 1 : 0));
		}

		inline bool is_encrypted(data_view in) {
			return in.size() >= encrypted_header_size && std::equal(magic.begin(), magic.end(), in.begin()) &&
				   in[magic.size()] == ContentEncrypted;
		}

		// An open QOC file: the header and a list of its chunks, still packed.
		struct packed_file {
			struct chunk_info {
				std::uint64_t start; // where it starts in the data
				size_t size;		 // how much data it holds
				std::uint32_t sum;
				size_t
				  chain; // the number of the first chunk of its chain; only chunks from there on are needed to unpack this one
				chunk_settings settings;
				data_view content;
			};

			bool archive	   = false; // the data is a folder, see folder.hpp
			std::uint64_t size = 0;		// after unpacking
			std::vector<chunk_info> chunks;

			std::uint64_t known() const {
				return chunks.empty() ? 0 : chunks.back().start + chunks.back().size;
			} // this much is in `chunks`
		};

		// Reads the header of the next chunk and adds the chunk to the file, without its content. Returns the size of
		// the content in the file, or 0 if the header makes no sense.
		inline size_t read_chunk_header(byte_reader& reader, packed_file& file) {
			const size_t bytes = reader.number(4), size = reader.number(4);
			const auto sum = static_cast<std::uint32_t>(reader.number(4));
			chunk_settings c;
			c.unit				 = reader.byte();
			const size_t filter	 = reader.byte();
			c.filter			 = static_cast<filter_type>(filter);
			c.phase				 = reader.byte();
			const size_t flags	 = reader.byte();
			c.linked			 = (flags & 1u) != 0;
			c.split_fresh		 = (flags & 2u) != 0;
			c.step				 = reader.number(2);
			const bool unit_byte = c.filter == filter_type::UnitByte || c.filter == filter_type::UnitByteStep;
			const bool phase_ok	 = unit_byte						  ? (c.unit == 3 || c.unit == 4) && c.phase < c.unit :
								   c.filter == filter_type::Predict16 ? c.phase < 2 && c.step % 2 == 0 :
																		c.filter == filter_type::Parts || c.phase == 0;
				if (reader.failed || bytes == 0 || bytes > size || size > max_chunk || size > file.size - file.known() ||
					c.unit == 0 || filter > 7 || flags > 3 || !phase_ok || (c.linked && file.chunks.empty()) || c.step == 0) {
					return 0;
				}
			const size_t chain = c.linked ? file.chunks.back().chain : file.chunks.size();
				if (c.linked && file.known() + size - file.chunks[chain].start > max_block) { return 0; }
			file.chunks.push_back({ file.known(), size, sum, chain, c, {} });
			return bytes;
		}

		// Reads the header of the file, without the chunks.
		inline expected<packed_file> open_header(data_view in) {
				if (in.size() < header_size || !std::equal(magic.begin(), magic.end(), in.begin())) {
					return fail(error_code::NotQoc);
				}
			byte_reader reader(in.subspan(magic.size()));
			const size_t content = reader.byte();
				if (content == ContentEncrypted) { return fail(error_code::NeedsPassword); }
				if (content > ContentEncrypted) { return fail(error_code::UnknownVersion); }
			packed_file file;
			file.archive = content == ContentFolder;
			file.size	 = reader.number(8);
			return file;
		}

		inline expected<packed_file> open(data_view in) {
			expected<packed_file> file = open_header(in);
				if (!file) { return file; }
			byte_reader reader(in.subspan(header_size));
				while (file->known() < file->size) {
					const bool cut_off = reader.left() < chunk_header_size;
					const size_t bytes = read_chunk_header(reader, *file);
						if (cut_off || (bytes > 0 && bytes > reader.left())) { return fail(error_code::CutOff); }
						if (bytes == 0) { return fail(error_code::Damaged, "chunk header"); }
					file->chunks.back().content = reader.take(bytes);
				}
				if (reader.left() > 0) { return fail(error_code::Damaged, "size of the data"); }
			return file;
		}

		// The number of the chunk with this place, that is the last one that starts at or before it.
		inline size_t chunk_at(const packed_file& file, std::uint64_t place) {
			return static_cast<size_t>(std::ranges::upper_bound(file.chunks, place, {}, &packed_file::chunk_info::start) -
									   file.chunks.begin()) -
				   1;
		}

		// Unpacks `length` bytes of data starting at `begin`. Only touches the chunks that hold them
		// and earlier ones of the same chain.
		inline expected<buffer> decode_range(const packed_file& file, std::uint64_t begin, std::uint64_t length,
		  unsigned threads = 0) {
				if (begin > file.size || length > file.size - begin) { return fail(error_code::OutOfRange); }
				if (length == 0) { return buffer {}; }
			const size_t first = file.chunks[chunk_at(file, begin)].chain, last = chunk_at(file, begin + length - 1);
			const std::uint64_t start = file.chunks[first].start;

			buffer out(file.chunks[last].start + file.chunks[last].size - start);
			std::atomic<bool> ok = true;
			const size_t count	 = last - first + 1;
			auto piece_of		 = [&](size_t i) {
				return std::span(out).subspan(file.chunks[first + i].start - start, file.chunks[first + i].size);
			};

			// First all chunks without undoing filters, because later ones may copy from them. in_parallel starts them
			// in order, so the one we wait for is always already running or finished.
			chunk_progress progress(count);
			in_parallel(count, threads, [&](size_t i) {
				const packed_file::chunk_info& chunk = file.chunks[first + i];
				const at_exit finished([&] { progress.set(i, chunk.size); }); // also after an error, so that nobody waits forever
				const size_t chain		= chunk.chain - first;
				const auto need_earlier = [&](size_t farther, size_t nearer) {
					const std::uint64_t from = chunk.start - farther, to = chunk.start - nearer;
						for (size_t k = i; k-- > chain;) {
							const packed_file::chunk_info& earlier = file.chunks[first + k];
								if (earlier.start < to) {
									progress.wait_for(k,
									  static_cast<size_t>(std::min<std::uint64_t>(to - earlier.start, earlier.size)));
								}
								if (earlier.start <= from) { break; }
						}
				};
				// Without a filter we compute the sum right away, while the data is still in the processor's fast memory.
				checksum_state sum;
				const auto ready = [&](size_t n) {
					progress.set(i, n);
						if (chunk.settings.filter == filter_type::None) { sum.add(piece_of(i).first(n)); }
				};
				const auto before = static_cast<size_t>(chunk.start - file.chunks[first + chain].start);
					if (!decode_chunk(chunk.content, piece_of(i), chunk.settings, before, need_earlier, ready)) { ok = false; }
					if (chunk.settings.filter == filter_type::None && sum.finish(piece_of(i)) != chunk.sum) { ok = false; }
			});
			in_parallel(count, threads, [&](size_t i) {
				const packed_file::chunk_info& chunk = file.chunks[first + i];
					if (!ok || chunk.settings.filter == filter_type::None) { return; }
				undo_filter(piece_of(i), chunk.settings);
					if (checksum(piece_of(i)) != chunk.sum) { ok = false; }
			});
				if (!ok) { return fail(error_code::Damaged, "the checksum does not match"); }
			out.resize(begin - start + length);
			out.erase(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(begin - start));
			return out;
		}

	} // namespace detail

	/// @brief Unpacks data packed by qoc::encode or qoc::pack without a password. For a packed folder it gives the list of files
	/// and their contents, one after another: open it with qoc::archive instead.
	/// @param packed The packed data.
	/// @param threads How many threads to use, 0 = as many as the processor has.
	/// @return The data, or an error when it is not a QOC file, is damaged, cut off or encrypted.
	/// @ingroup qoc_decode
	[[nodiscard]] inline expected<buffer> decode(const data_view packed, const unsigned threads = 0) {
		expected<detail::packed_file> file = detail::open(packed);
			if (!file) { return detail::pass(file); }
		return detail::decode_range(*file, 0, file->size, threads);
	}

	/// @brief Releases the memory that unpacking keeps for the next calls in this thread. It is allocated again when it is needed.
	/// @details A thread that unpacks keeps up to a few times the size of the largest chunk. The memory is also released when the
	/// thread ends.
	/// @ingroup qoc_decode
	inline void release_thread_memory() { detail::thread_streams() = {}; }

} // namespace qoc

#endif // _QOC_DECODE_HPP_
