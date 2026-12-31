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

#include <qoc/qoc_disk.hpp>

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

inline size_t cryptParts(std::uint64_t size) { return static_cast<size_t>((size + cryptPart - 1) / cryptPart); }

// The size of the file inside, read from the header of an encrypted file. Rejects a header that makes no sense.
inline std::uint64_t readCryptHeader(View header) {
    if (!isEncrypted(header)) fail("the file is not encrypted");
    Reader reader(header.subspan(4));
    const std::uint64_t size = reader.number(8);
    reader.take(saltSize);
    const std::uint64_t memory = reader.number(4), passes = reader.number(4);
    if (size == 0 || size > ~std::uint64_t{0} / 2) fail("the file is damaged (its size)");
    if (memory < 8 || memory > maxKeyCost.memory || passes < 1 || passes > maxKeyCost.passes) fail("the file is damaged (cost of the key)");
    return size;
}

inline Bytes makeCryptHeader(KeyCost cost) {
    std::array<Byte, saltSize> salt;
    fillRandom(salt);
    Bytes header(magic.begin(), magic.end());
    put(header, Encrypted, 1);
    put(header, 0, 8);  // the size of the file inside; EncryptedSink writes it in the end
    append(header, salt);
    put(header, cost.memory, 4);
    put(header, cost.passes, 4);
    return header;
}

// Encrypts everything written to it and passes it on.
class EncryptedSink : public Sink {
public:
    EncryptedSink(Sink& to, const Secret& password, unsigned threads = 0, KeyCost cost = {}) : EncryptedSink(to, password, threads, makeCryptHeader(cost)) {}

    void write(View data) override {
        append(waiting_, data);
        // The last part is encrypted differently, and we do not know yet which one it is, so we always keep one.
        if (waiting_.size() > cryptPart) lock((waiting_.size() - 1) / cryptPart, false);
    }
    void finish() override {
        lock(1, true);
        to_.finish();
        Bytes size;
        put(size, written_, 8);
        to_.change(4, size);
    }
    void change(std::uint64_t, View) override { fail("encrypted data cannot be changed"); }
    std::uint64_t written() const override { return to_.written(); }

private:
    EncryptedSink(Sink& to, const Secret& password, unsigned threads, const Bytes& header) : to_(to), cipher_(header, password), threads_(threads) { to.write(header); }

    void lock(size_t count, bool last) {
        const size_t size = std::min(waiting_.size(), count * cryptPart);
        Bytes out(size + count * sealSize);
        inParallel(count, threads_, [&](size_t i) {
            const View part = View(waiting_).subspan(i * cryptPart, std::min(cryptPart, size - i * cryptPart));
            cipher_.lock(part_ + i, last, part, std::span(out).subspan(i * (cryptPart + sealSize), part.size() + sealSize));
        });
        to_.write(out);
        part_ += count;
        written_ += size;
        waiting_.erase(waiting_.begin(), waiting_.begin() + static_cast<std::ptrdiff_t>(size));
    }

    Sink& to_;
    Cipher cipher_;
    unsigned threads_;
    Bytes waiting_;
    size_t part_ = 0;  // the number of the next part
    std::uint64_t written_ = 0;  // without the header and seals
};

// Decrypts another source. No byte is given away before its part has been checked.
class DecryptedSource : public Source {
public:
    DecryptedSource(Source& from, const Secret& password, unsigned threads = 0) : DecryptedSource(from, password, threads, from.read(0, encryptedHeaderSize)) {}

    using Source::read;
    void read(std::uint64_t place, std::span<Byte> out) override {
        if (place > size_ || out.size() > size_ - place) fail("the file is cut off");
        if (out.empty()) return;
        const size_t first = static_cast<size_t>(place / cryptPart), last = static_cast<size_t>((place + out.size() - 1) / cryptPart);
        if (first == last) return copyTo(out, place - std::uint64_t{first} * cryptPart, onePart(first));
        const std::uint64_t begin = std::uint64_t{first} * cryptPart;
        const size_t size = static_cast<size_t>(std::min<std::uint64_t>(size_ - begin, std::uint64_t{last - first + 1} * cryptPart));
        copyTo(out, place - begin, unlock(first, last - first + 1, size));
    }
    bool endsAt(std::uint64_t place) override { return place == size_; }

private:
    DecryptedSource(Source& from, const Secret& password, unsigned threads, const Bytes& header)
        : from_(from), size_(readCryptHeader(header)), parts_(cryptParts(size_)), cipher_(header, password), threads_(threads) {
        // The last part is marked, so if it is right, then the size is right too and nobody has cut off the end.
        onePart(parts_ - 1);
        if (!from.endsAt(encryptedSize(size_))) fail("the file is damaged (size of the data)");
    }

    static void copyTo(std::span<Byte> out, std::uint64_t place, const Bytes& data) { std::ranges::copy(View(data).subspan(static_cast<size_t>(place), out.size()), out.begin()); }

    // Small reads usually hit the same part several times, so we remember it.
    const Bytes& onePart(size_t number) {
        if (number != knownNumber_) {
            known_ = unlock(number, 1, static_cast<size_t>(std::min<std::uint64_t>(cryptPart, size_ - std::uint64_t{number} * cryptPart)));
            knownNumber_ = number;
        }
        return known_;
    }
    Bytes unlock(size_t first, size_t count, size_t size) {
        const Bytes locked = from_.read(encryptedHeaderSize + std::uint64_t{first} * (cryptPart + sealSize), size + count * sealSize);
        Bytes out(size);
        std::atomic<bool> ok = true;
        inParallel(count, threads_, [&](size_t i) {
            const auto part = std::span(out).subspan(i * cryptPart, std::min(cryptPart, size - i * cryptPart));
            if (!cipher_.unlock(first + i, first + i + 1 == parts_, View(locked).subspan(i * (cryptPart + sealSize), part.size() + sealSize), part)) ok = false;
        });
        // We do not know which one is true, because both cases look the same from outside.
        if (!ok) fail("wrong password, or the file was changed");
        return out;
    }

    Source& from_;
    std::uint64_t size_;
    size_t parts_;
    Cipher cipher_;
    unsigned threads_;
    Bytes known_;
    size_t knownNumber_ = ~size_t{0};
};

}  // namespace qoc
