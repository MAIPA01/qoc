/*
 * qoc - Quite OK Compression
 *
 * Licensed under the BSD 3-Clause License with Attribution Requirement.
 * See the LICENSE file for details: https://github.com/MAIPA01/qoc/blob/main/LICENSE
 *
 * Copyright (c) 2026, Patryk Antosik (MAIPA01)
 */

// QOC's shared tools for reading and writing bytes.
//
// RULE: every number longer than a byte is stored as little-endian, that is starting with the
// lowest byte. The number 0x1234 is the bytes 34 12 in the file. This always holds, whatever the
// processor, so numbers are only written and read with the functions here.

#pragma once
#ifndef _QOC_BYTES_HPP_
#define _QOC_BYTES_HPP_

#include <qoc/config.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <xmmintrin.h>
#endif

#if !_QOC_HAS_BYTESWAP
#if defined(__GNUC__) || defined(__clang__)
#define _QOC_BSWAP16(x) __builtin_bswap16(x)
#define _QOC_BSWAP32(x) __builtin_bswap32(x)
#define _QOC_BSWAP64(x) __builtin_bswap64(x)
#else
#include <cstdlib>
#define _QOC_BSWAP16(x) _byteswap_ushort(x)
#define _QOC_BSWAP32(x) _byteswap_ulong(x)
#define _QOC_BSWAP64(x) _byteswap_uint64(x)
#endif
#endif

namespace qoc {

	/**
	 * @defgroup qoc_bytes bytes
	 * @ingroup qoc
	 * @brief Types for data in memory (<qoc/bytes.hpp>).
	 * @{
	 */

	/// @brief One byte of data.
	using byte_t	= std::uint8_t;
	/// @brief Data that belongs to somebody else: it is not copied, so it has to stay where it is.
	using data_view = std::span<const byte_t>;

	/// @}

	// A namespace of its own, because functions called with a qoc::buffer are also looked up here. In detail they would get
	// in the way of functions of your program with the same names.
	namespace detail::memory {

		// A plain std::vector first fills new space with zeros. We write to it right away, so we skip that.
		// Where zeros are needed, ask for them: resize(n, 0).
		template<typename T>
		struct no_zeros_allocator : std::allocator<T> {
			no_zeros_allocator() = default;

			template<typename U>
			no_zeros_allocator(const no_zeros_allocator<U>&) noexcept {}

			template<typename U>
			struct rebind {
				using other = no_zeros_allocator<U>;
			};

			template<typename U>
			void construct(U* place) {
				::new (static_cast<void*>(place)) U;
			}

			template<typename U, typename... Values>
			void construct(U* place, Values&&... values) {
				::new (static_cast<void*>(place)) U(std::forward<Values>(values)...);
			}
		};

	} // namespace detail::memory

	/// @brief Data in memory. An ordinary std::vector, only resize() does not fill new places with zeros: they hold anything.
	/// @ingroup qoc_bytes
	using buffer = std::vector<byte_t, detail::memory::no_zeros_allocator<byte_t>>;

	namespace detail {

		using std::size_t;

		// Reverses the order of bytes. mstd::swap_endians does the same, but GCC does not turn its loop into one instruction, and
		// reading Huffman codes needs one.
		template<class T>
		[[nodiscard]] inline T swap_bytes(const T value) noexcept {
#if _QOC_HAS_BYTESWAP
			return std::byteswap(value);
#else
				if constexpr (sizeof(T) == 8) { return static_cast<T>(_QOC_BSWAP64(static_cast<std::uint64_t>(value))); }
				else if constexpr (sizeof(T) == 4) { return static_cast<T>(_QOC_BSWAP32(static_cast<std::uint32_t>(value))); }
				else { return static_cast<T>(_QOC_BSWAP16(static_cast<std::uint16_t>(value))); }
#endif
		}

		inline void put(buffer& out, std::uint64_t value, unsigned bytes) {
				for (unsigned i = 0; i < bytes; ++i) { out.push_back(static_cast<byte_t>(value >> (8u * i))); }
		}

		// A number of any length: 7 bits per byte, starting with the lowest. The highest bit of a byte
		// tells that another one follows. Small numbers take only one byte.
		inline void put_short(buffer& out, std::uint64_t value) {
				for (; value >= 128; value >>= 7u) { out.push_back(static_cast<byte_t>(value % 128 + 128)); }
			out.push_back(static_cast<byte_t>(value));
		}

		inline void append(buffer& out, data_view data) { out.insert(out.end(), data.begin(), data.end()); }

		template<class T>
		T load(const byte_t* p) {
			T value;
			std::memcpy(&value, p, sizeof value);
				if constexpr (std::endian::native == std::endian::big) { value = swap_bytes(value); }
			return value;
		}

		template<typename T>
		void store(byte_t* p, T value) {
				if constexpr (std::endian::native == std::endian::big) { value = swap_bytes(value); }
			std::memcpy(p, &value, sizeof value);
		}

		// 8 bytes as a number whose first byte is the highest one. This is how successive bits are read.
		inline std::uint64_t load_big(const byte_t* p) { return swap_bytes(load<std::uint64_t>(p)); }

		// A hint for the processor: this data is needed soon. It does not change the result, only the time.
		inline void prefetch([[maybe_unused]] const void* p) {
#if defined(__GNUC__) || defined(__clang__)
			__builtin_prefetch(p);
#elif defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
			_mm_prefetch(static_cast<const char*>(p), _MM_HINT_T0);
#endif
		}

		// Checksum: 4 bytes that almost certainly differ if even one bit of the data changes.
		// Mixes 8 bytes at a time and counts missing bytes at the end as zeros.
		class checksum_state {
		public:
			// The data is ready up to the end of `data`. Adds whatever has not been counted yet, 32 bytes at a time.
			void add(data_view data) {
				// Four sums at once, because a single one would have to wait for the previous multiplication.
				// Word number i (8 bytes, the last one padded with zeros) goes to sum number i % 4.
				auto sums = _sums;
					for (; _done + 32 <= data.size(); _done += 32) {
							for (size_t k = 0; k < 4; ++k) { sums[k] = _mix(sums[k], load<std::uint64_t>(&data[_done + 8 * k])); }
					}
				_sums = sums;
			}

			std::uint32_t finish(data_view data) {
				add(data);
					for (size_t k = 0; _done < data.size(); _done += 8, ++k) {
						std::uint64_t word = 0;
							for (size_t b = 0; b < 8 && _done + b < data.size(); ++b) {
								word |= std::uint64_t { data[_done + b] } << (8 * b);
							}
						_sums[k] = _mix(_sums[k], word);
					}
				std::uint64_t all = data.size();
					for (const std::uint64_t part : _sums) { all = _mix(all, part); }
				return static_cast<std::uint32_t>(all);
			}

		private:
			static std::uint64_t _mix(std::uint64_t sum, std::uint64_t word) {
				sum = (sum ^ word) * 0x9E37'79B1'85EB'CA87u;
				return sum ^ sum >> 32u;
			}

			std::array<std::uint64_t, 4> _sums { 0, 1, 2, 3 };
			size_t _done = 0;
		};

		inline std::uint32_t checksum(data_view data) { return checksum_state().finish(data); }

		// Reads one byte after another. When there are none left, it gives zeros and remembers `failed`,
		// so a damaged file cannot reach outside the buffer.
		class byte_reader {
		public:
			byte_reader() = default;

			explicit byte_reader(data_view data) : _position(data.data()), _end(data.data() + data.size()) {}

			bool failed = false;

			data_view rest() const { return { _position, _end }; } // everything not read yet

			size_t left() const { return static_cast<size_t>(_end - _position); }

			bool finished() const { return !failed && left() == 0; }

			data_view take(size_t n) {
					if (n > left()) {
						failed = true;
						return {};
					}
				_position += n;
				return { _position - n, n };
			}

			size_t byte() {
					if (_position == _end) {
						failed = true;
						return 0;
					}
				return *_position++;
			}

			std::uint64_t number(unsigned bytes) {
				std::uint64_t value = 0;
					for (unsigned i = 0; i < bytes; ++i) { value |= std::uint64_t { byte() } << (8u * i); }
				return value;
			}

			std::uint64_t short_number() { // see put_short
				std::uint64_t value = 0;
					for (unsigned shift = 0; shift < 64; shift += 7) {
						const std::uint64_t part = byte();
						value |= (part & 127u) << shift;
							if (part < 128) { return value; }
					}
				failed = true;
				return 0;
			}

		private:
			const byte_t* _position = nullptr;
			const byte_t* _end		= nullptr;
		};

	} // namespace detail
} // namespace qoc

#endif // _QOC_BYTES_HPP_
