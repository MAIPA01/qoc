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
#include <expected>
#include <memory>
#include <stdexcept>
#include <string>

#include <monocypher.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#else
#include <unistd.h>
#ifdef __APPLE__
#include <sys/random.h>
#endif
#endif

#include <qoc/qoc_encode.hpp>

namespace qoc {

// How much does checking one password cost? The values go to the file, so they can be raised some day.
struct KeyCost {
    std::uint32_t memory = 256u << 10, passes = 3;  // 256 MiB
};
constexpr KeyCost maxKeyCost{1u << 20, 16};  // we reject more, so that a malicious file cannot take all the memory

constexpr size_t cryptPart = 1u << 20, sealSize = 16, saltSize = 16;

// A text or key that disappears from memory in the end.
struct Secret {
    std::string text;
    Secret() = default;
    explicit Secret(std::string value) : text(std::move(value)) {}
    Secret(const Secret&) = delete;
    Secret& operator=(const Secret&) = delete;
    ~Secret() { crypto_wipe(text.data(), text.size()); }
};

// Random bytes straight from the system.
inline void fillRandom(std::span<Byte> out) {
#ifdef _WIN32
    const bool ok = BCryptGenRandom(nullptr, out.data(), static_cast<ULONG>(out.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
#else
    const bool ok = getentropy(out.data(), out.size()) == 0;
#endif
    if (!ok) throw std::runtime_error("the system gave no random bytes, so it is not possible to encrypt safely");
}

class Cipher {
public:
    // `header` is the header of the encrypted file.
    Cipher(View header, const Secret& password) {
        Reader reader(header.subspan(12));
        const View salt = reader.take(saltSize);
        const auto memory = static_cast<std::uint32_t>(reader.number(4)), passes = static_cast<std::uint32_t>(reader.number(4));
        const auto work = std::make_unique_for_overwrite<std::uint64_t[]>(std::size_t{memory} * 128);
        crypto_argon2(key_.data(), 32, work.get(), {CRYPTO_ARGON2_ID, memory, passes, 1},
                      {reinterpret_cast<const std::uint8_t*>(password.text.data()), salt.data(), static_cast<std::uint32_t>(password.text.size()), saltSize},
                      crypto_argon2_no_extras);
    }
    Cipher(const Cipher&) = delete;
    Cipher& operator=(const Cipher&) = delete;
    ~Cipher() { crypto_wipe(key_.data(), key_.size()); }

    // `out` has sealSize more bytes than `in`.
    void lock(size_t part, bool last, View in, std::span<Byte> out) const {
        crypto_aead_lock(out.data(), &out[in.size()], key_.data(), nonce(part, last).data(), nullptr, 0, in.data(), in.size());
    }
    bool unlock(size_t part, bool last, View in, std::span<Byte> out) const {
        return crypto_aead_unlock(out.data(), &in[out.size()], key_.data(), nonce(part, last).data(), nullptr, 0, in.data(), out.size()) == 0;
    }

private:
    // The key is different in every file, so it is enough that part numbers do not repeat.
    // The last part is marked, so that nobody can cut off the end of a file unnoticed.
    static std::array<Byte, 24> nonce(size_t part, bool last) {
        std::array<Byte, 24> result{};
        for (size_t i = 0; i < 8; ++i) result[i] = static_cast<Byte>(std::uint64_t{part} >> (8 * i));
        result[8] = last;
        return result;
    }
    std::array<Byte, 32> key_{};
};

inline Bytes encrypt(View file, const Secret& password, unsigned threads = 0, KeyCost cost = {}) {
    std::array<Byte, saltSize> salt;
    fillRandom(salt);
    Bytes out(magic.begin(), magic.end());
    put(out, Encrypted, 1);
    put(out, file.size(), 8);
    append(out, salt);
    put(out, cost.memory, 4);
    put(out, cost.passes, 4);
    const Cipher cipher(out, password);

    const size_t parts = (file.size() + cryptPart - 1) / cryptPart;
    out.resize(static_cast<size_t>(encryptedSize(file.size())));
    inParallel(parts, threads, [&](size_t i) {
        const View part = file.subspan(i * cryptPart, std::min(cryptPart, file.size() - i * cryptPart));
        cipher.lock(i, i + 1 == parts, part, std::span(out).subspan(encryptedHeaderSize + i * (cryptPart + sealSize), part.size() + sealSize));
    });
    return out;
}

inline std::expected<Bytes, std::string_view> decrypt(View in, const Secret& password, unsigned threads = 0) {
    if (!isEncrypted(in)) return std::unexpected("the file is not encrypted");
    Reader reader(in.subspan(4));
    const std::uint64_t size = reader.number(8);
    reader.take(saltSize);
    const std::uint64_t memory = reader.number(4), passes = reader.number(4);
    if (size > in.size() || encryptedSize(size) != in.size()) return std::unexpected("the file is cut off or damaged");
    if (memory < 8 || memory > maxKeyCost.memory || passes < 1 || passes > maxKeyCost.passes) return std::unexpected("the file is damaged (cost of the key)");

    const Cipher cipher(in.first(encryptedHeaderSize), password);
    Bytes out(static_cast<size_t>(size));
    std::atomic<bool> ok = true;
    const size_t parts = (out.size() + cryptPart - 1) / cryptPart;
    inParallel(parts, threads, [&](size_t i) {
        const auto part = std::span(out).subspan(i * cryptPart, std::min(cryptPart, out.size() - i * cryptPart));
        if (!cipher.unlock(i, i + 1 == parts, in.subspan(encryptedHeaderSize + i * (cryptPart + sealSize), part.size() + sealSize), part)) ok = false;
    });
    // We do not know which one is true, because both cases look the same from outside.
    if (!ok) return std::unexpected("wrong password, or the file was changed");
    return out;
}

}  // namespace qoc
