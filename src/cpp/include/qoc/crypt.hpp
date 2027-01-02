/*
 * qoc - Quite OK Compression
 *
 * Licensed under the BSD 3-Clause License with Attribution Requirement.
 * See the LICENSE file for details: https://github.com/MAIPA01/qoc/blob/main/LICENSE
 *
 * Copyright (c) 2026, Patryk Antosik (MAIPA01)
 *
 * Encryption is done by Monocypher (https://monocypher.org), which has its own license, see THIRD_PARTY_NOTICES.md
 */

// Encrypting a .qoc file with a password.
//
// An encrypted file is a wrapper around an ordinary, finished .qoc file. Without the password only its
// size is visible: neither the content, nor the file names, nor the settings.
//
//   header (36 bytes): "qoc", kind = 2, size of the file inside u64, salt 16 bytes,
//                      memory in KiB u32, passes u32
//   parts:             1 MB of the encrypted file each (the last may be shorter) and a seal, 16 bytes
//
// There is no cryptography of our own here. The Monocypher library does all of it:
//   Argon2id           makes a key out of the password. It takes a lot of memory and time on purpose, to make
//                      guessing passwords expensive. Thanks to a random salt the same password gives a different key in every file.
//   XChaCha20-Poly1305 encrypts and seals. Changing a single bit, swapping parts or cutting the file
//                      breaks a seal, and the file is rejected.

#pragma once
#ifndef _QOC_CRYPT_HPP_
#define _QOC_CRYPT_HPP_

#include <qoc/bytes.hpp>
#include <qoc/decode.hpp>
#include <qoc/disk.hpp>
#include <qoc/error.hpp>
#include <qoc/file_system.hpp>

#include <monocypher.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#ifdef _WIN32
extern "C" long __stdcall BCryptGenRandom(void* algorithm, unsigned char* out, unsigned long size, unsigned long flags); // NOLINT
#else
#include <unistd.h>
#ifdef __APPLE__
#include <sys/random.h>
#endif
#endif

namespace qoc {

	/**
	 * @defgroup qoc_crypt crypt
	 * @ingroup qoc
	 * @brief Encryption with a password, for programs linked with qoc::crypt (<qoc/crypt.hpp>).
	 * @{
	 */

	/// @brief A text that disappears from memory in the end, for example a password.
	class secret {
	public:
		/// @brief Copies the text.
		explicit secret(const std::string_view text) : _text(text) {}

		/// @brief Takes over the text: no copy of it is left.
		explicit secret(std::string&& text) : _text(std::move(text)) {}

		secret(const secret&)			 = delete;
		secret& operator=(const secret&) = delete;
		secret(secret&&)				 = delete;
		secret& operator=(secret&&)		 = delete;

		/// @brief Overwrites the text in memory.
		~secret() { crypto_wipe(_text.data(), _text.size()); }

		/// @brief The text.
		[[nodiscard]] const std::string& text() const noexcept { return _text; }

	private:
		std::string _text;
	};

	/// @}

	namespace detail {

		// How much does checking one password cost? The values go to the file, so they can be raised some day.
		struct key_cost {
			std::uint32_t memory = 256u << 10u, passes = 3; // 256 MiB
		};

		inline constexpr key_cost max_key_cost { 1u << 20u,
			16 }; // we reject more, so that a malicious file cannot take all the memory

		inline constexpr size_t crypt_part = 1u << 20u, seal_size = 16, salt_size = 16;

		// Random bytes straight from the system.
		inline expected<void> fill_random(const std::span<byte_t> out) {
#ifdef _WIN32
			constexpr unsigned long system_generator = 2;
			const bool ok = BCryptGenRandom(nullptr, out.data(), static_cast<unsigned long>(out.size()), system_generator) == 0;
#else
			const bool ok = getentropy(out.data(), out.size()) == 0;
#endif
				if (!ok) { return fail(error_code::NoRandom); }
			return {};
		}

		class part_cipher {
		public:
			// `header` is the header of the encrypted file.
			part_cipher(data_view header, const secret& password) {
				byte_reader reader(header.subspan(12));
				const data_view salt = reader.take(salt_size);
				const auto memory	 = static_cast<std::uint32_t>(reader.number(4)),
						   passes	 = static_cast<std::uint32_t>(reader.number(4));
				const auto work		 = std::make_unique_for_overwrite<std::uint64_t[]>(std::size_t { memory } * 128);
				crypto_argon2(_key.data(), 32, work.get(), { CRYPTO_ARGON2_ID, memory, passes, 1 },
				  { reinterpret_cast<const std::uint8_t*>(password.text().data()), salt.data(),
					  static_cast<std::uint32_t>(password.text().size()), salt_size },
				  crypto_argon2_no_extras);
			}

			part_cipher(const part_cipher&)			   = delete;
			part_cipher& operator=(const part_cipher&) = delete;
			part_cipher(part_cipher&&)				   = delete;
			part_cipher& operator=(part_cipher&&)	   = delete;

			~part_cipher() { crypto_wipe(_key.data(), _key.size()); }

			// `out` has seal_size more bytes than `in`.
			void lock(size_t part, bool last, data_view in, std::span<byte_t> out) const {
				crypto_aead_lock(out.data(), &out[in.size()], _key.data(), _nonce(part, last).data(), nullptr, 0, in.data(),
				  in.size());
			}

			bool unlock(size_t part, bool last, data_view in, std::span<byte_t> out) const {
				return crypto_aead_unlock(out.data(), &in[out.size()], _key.data(), _nonce(part, last).data(), nullptr, 0,
						 in.data(), out.size()) == 0;
			}

		private:
			// The key is different in every file, so it is enough that part numbers do not repeat.
			// The last part is marked, so that nobody can cut off the end of a file unnoticed.
			static std::array<byte_t, 24> _nonce(size_t part, bool last) {
				std::array<byte_t, 24> result {};
					for (size_t i = 0; i < 8; ++i) { result[i] = static_cast<byte_t>(std::uint64_t { part } >> (8 * i)); }
				result[8] = last ? 1 : 0;
				return result;
			}

			std::array<byte_t, 32> _key {};
		};

		inline size_t crypt_parts(std::uint64_t size) { return static_cast<size_t>((size + crypt_part - 1) / crypt_part); }

		// The size of the file inside, read from the header of an encrypted file. Rejects a header that makes no sense.
		inline expected<std::uint64_t> read_crypt_header(const data_view header) {
				if (!is_encrypted(header)) { return fail(error_code::NotQoc); }
			byte_reader reader(header.subspan(4));
			const std::uint64_t size = reader.number(8);
			reader.take(salt_size);
			const std::uint64_t memory = reader.number(4), passes = reader.number(4);
				if (size == 0 || size > ~std::uint64_t { 0 } / 2) { return fail(error_code::Damaged, "its size"); }
				if (memory < 8 || memory > max_key_cost.memory || passes < 1 || passes > max_key_cost.passes) {
					return fail(error_code::Damaged, "cost of the key");
				}
			return size;
		}

		// Encrypts everything written to it and passes it on.
		class encrypted_sink final : public data_sink {
		public:
			explicit encrypted_sink(data_sink& to, const unsigned threads = 0) : _to(&to), _threads(threads) {}

			// Call before the first write.
			expected<void> start(const secret& password, const key_cost cost = {}) {
				std::array<byte_t, salt_size> salt {};
					if (expected<void> done = fill_random(salt); !done) { return done; }
				buffer header(magic.begin(), magic.end());
				put(header, ContentEncrypted, 1);
				put(header, 0, 8); // the size of the file inside; finish() writes it in the end
				append(header, salt);
				put(header, cost.memory, 4);
				put(header, cost.passes, 4);
				_cipher.emplace(header, password);
				return _to->write(header);
			}

			expected<void> write(const data_view data) override {
				append(_waiting, data);
					// The last part is encrypted differently, and we do not know yet which one it is, so we always keep one.
					if (_waiting.size() > crypt_part) { return _lock((_waiting.size() - 1) / crypt_part, false); }
				return {};
			}

			expected<void> finish() override {
					if (expected<void> done = _lock(1, true); !done) { return done; }
				buffer size;
				put(size, _written, 8);
					if (expected<void> done = _to->change(4, size); !done) { return done; }
				return _to->finish();
			}

			expected<void> change(std::uint64_t, data_view) override {
				return fail(error_code::InvalidArgument, "encrypted data cannot be changed");
			}

			std::uint64_t written() const override { return _to->written(); }

		private:
			expected<void> _lock(const size_t count, const bool last) {
				const size_t size = std::min(_waiting.size(), count * crypt_part);
				buffer out(size + count * seal_size);
				in_parallel(count, _threads, [&](const size_t i) {
					const data_view part =
					  data_view(_waiting).subspan(i * crypt_part, std::min(crypt_part, size - i * crypt_part));
					_cipher->lock(_part + i, last, part,
					  std::span(out).subspan(i * (crypt_part + seal_size), part.size() + seal_size));
				});
				_part += count;
				_written += size;
				_waiting.erase(_waiting.begin(), _waiting.begin() + static_cast<std::ptrdiff_t>(size));
				return _to->write(out);
			}

			data_sink* _to;
			unsigned _threads;
			std::optional<part_cipher> _cipher;
			buffer _waiting;
			size_t _part		   = 0; // the number of the next part
			std::uint64_t _written = 0; // without the header and seals
		};

		// Decrypts another source. No byte is given away before its part has been checked.
		class decrypted_source final : public data_source {
		public:
			static expected<std::unique_ptr<data_source>> open(const data_source& from, const secret& password,
			  const unsigned threads = 0) {
				expected<buffer> header = from.take(0, encrypted_header_size);
					if (!header) { return pass(header); }
				expected<std::uint64_t> size = read_crypt_header(*header);
					if (!size) { return pass(size); }
				auto source = std::unique_ptr<decrypted_source>(new decrypted_source(from, *size, *header, password, threads));
					// The last part is marked, so if it is right, then the size is right too and nobody has cut off the end.
					if (expected<part_pointer> last = source->_one_part(source->_parts - 1); !last) { return pass(last); }
				expected<bool> ends = from.ends_at(encrypted_size(*size));
					if (!ends) { return pass(ends); }
					if (!*ends) { return fail(error_code::Damaged, "size of the data"); }
				source->_password_fits = true;
				return source;
			}

			expected<void> read(const std::uint64_t place, const std::span<byte_t> out) const override {
					if (place > _size || out.size() > _size - place) { return fail(error_code::CutOff); }
					if (out.empty()) { return {}; }
				const auto first  = static_cast<size_t>(place / crypt_part),
						   last	  = static_cast<size_t>((place + out.size() - 1) / crypt_part);
				const auto within = static_cast<size_t>(place % crypt_part);
					if (first == last) {
						expected<part_pointer> part = _one_part(first);
							if (!part) { return pass(part); }
						std::ranges::copy(data_view(**part).subspan(within, out.size()), out.begin());
						return {};
					}
				expected<buffer> data = _unlock(first, last - first + 1);
					if (!data) { return pass(data); }
				std::ranges::copy(data_view(*data).subspan(within, out.size()), out.begin());
				return {};
			}

			expected<bool> ends_at(const std::uint64_t place) const override {
					if (place > _size) { return fail(error_code::CutOff); }
				return place == _size;
			}

		private:
			using part_pointer = std::shared_ptr<const buffer>;

			decrypted_source(const data_source& from, const std::uint64_t size, const data_view header, const secret& password,
			  const unsigned threads)
				: _from(&from), _size(size), _parts(crypt_parts(size)), _cipher(header, password), _threads(threads) {}

			// Small reads usually hit the same part several times, so we remember it.
			expected<part_pointer> _one_part(const size_t number) const {
				{
					const std::scoped_lock guard(_known_lock);
						if (_known && _known_number == number) { return _known; }
				}
				expected<buffer> data = _unlock(number, 1); // other threads do not have to wait for it
					if (!data) { return pass(data); }
				auto part = std::make_shared<const buffer>(std::move(*data));
				const std::scoped_lock guard(_known_lock);
				_known		  = part;
				_known_number = number;
				return part;
			}

			expected<buffer> _unlock(const size_t first, const size_t count) const {
				const auto size = static_cast<size_t>(std::min<std::uint64_t>(_size - std::uint64_t { first } * crypt_part,
				  std::uint64_t { count } * crypt_part));
				expected<buffer> locked = _from->take(encrypted_header_size + std::uint64_t { first } * (crypt_part + seal_size),
				  size + count * seal_size);
					if (!locked) { return locked; }
				buffer out(size);
				std::atomic<bool> ok = true;
				in_parallel(count, _threads, [&](const size_t i) {
					const auto part = std::span(out).subspan(i * crypt_part, std::min(crypt_part, size - i * crypt_part));
						if (!_cipher.unlock(first + i, first + i + 1 == _parts,
							  data_view(*locked).subspan(i * (crypt_part + seal_size), part.size() + seal_size), part)) {
							ok = false;
						}
				});
					// Both a wrong password and a changed file look the same, but only until a part has been opened.
					if (!ok) {
						return _password_fits ? fail(error_code::Damaged, "encrypted data") : fail(error_code::WrongPassword);
					}
				return out;
			}

			const data_source* _from;
			std::uint64_t _size;
			size_t _parts;
			part_cipher _cipher;
			unsigned _threads;
			bool _password_fits = false;	// has any part been opened? Set before other threads can use this object
			mutable std::mutex _known_lock; // of the two below
			mutable part_pointer _known;
			mutable size_t _known_number = 0;
		};

	} // namespace detail
} // namespace qoc

#endif // _QOC_CRYPT_HPP_
