// Szyfrowanie pliku .qoc hasłem.
//
// Zaszyfrowany plik to opakowanie na zwykły, gotowy plik .qoc. Bez hasła nie widać nic poza jego
// wielkością: ani treści, ani nazw plików, ani ustawień.
//
//   nagłówek (36 bajtów): "qoc", flagi = 4, wielkość pliku w środku u64, sól 16 bajtów,
//                         pamięć w KiB u32, przebiegi u32
//   części:               po 1 MB zaszyfrowanego pliku (ostatnia może być krótsza) i pieczęć, 16 bajtów
//
// Nie ma tu własnej kryptografii. Całą robi biblioteka Monocypher:
//   Argon2id           robi z hasła klucz. Celowo zajmuje dużo pamięci i czasu, żeby zgadywanie haseł
//                      było drogie. Losowa sól sprawia, że to samo hasło daje w każdym pliku inny klucz.
//   XChaCha20-Poly1305 szyfruje i pieczętuje. Zmiana choćby jednego bitu, przestawienie części albo
//                      obcięcie pliku psuje pieczęć i plik zostaje odrzucony.

#pragma once
#include <expected>
#include <memory>
#include <stdexcept>
#include <string>

#include <monocypher.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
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

// Ile kosztuje sprawdzenie jednego hasła? Wartości trafiają do pliku, więc można je kiedyś zwiększyć.
struct KeyCost {
    std::uint32_t memory = 256u << 10, passes = 3;  // 256 MiB
};
constexpr KeyCost maxKeyCost{1u << 20, 16};  // więcej odrzucamy, żeby złośliwy plik nie zajął całej pamięci

constexpr size_t cryptPart = 1u << 20, sealSize = 16, saltSize = 16;

// Tekst albo klucz, który na końcu znika z pamięci.
struct Secret {
    std::string text;
    Secret() = default;
    explicit Secret(std::string value) : text(std::move(value)) {}
    Secret(const Secret&) = delete;
    Secret& operator=(const Secret&) = delete;
    ~Secret() { crypto_wipe(text.data(), text.size()); }
};

// Losowe bajty prosto z systemu.
inline void fillRandom(std::span<Byte> out) {
#ifdef _WIN32
    const bool ok = BCryptGenRandom(nullptr, out.data(), static_cast<ULONG>(out.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
#else
    const bool ok = getentropy(out.data(), out.size()) == 0;
#endif
    if (!ok) throw std::runtime_error("system nie dał losowych bajtów, więc nie da się bezpiecznie zaszyfrować");
}

class Cipher {
public:
    // `header` jest częścią każdej pieczęci, więc jego też nie da się zmienić.
    Cipher(View header, const Secret& password) : header_(header.begin(), header.end()) {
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

    // `out` ma o sealSize bajtów więcej niż `in`.
    void lock(size_t part, View in, std::span<Byte> out) const {
        crypto_aead_lock(out.data(), &out[in.size()], key_.data(), nonce(part).data(), header_.data(), header_.size(), in.data(), in.size());
    }
    bool unlock(size_t part, View in, std::span<Byte> out) const {
        return crypto_aead_unlock(out.data(), &in[out.size()], key_.data(), nonce(part).data(), header_.data(), header_.size(), in.data(), out.size()) == 0;
    }

private:
    // Klucz jest w każdym pliku inny, więc wystarczy, że numery części się nie powtarzają.
    static std::array<Byte, 24> nonce(size_t part) {
        std::array<Byte, 24> result{};
        for (size_t i = 0; i < 8; ++i) result[i] = static_cast<Byte>(std::uint64_t{part} >> (8 * i));
        return result;
    }
    Bytes header_;
    std::array<Byte, 32> key_{};
};

inline Bytes encrypt(View file, const Secret& password, unsigned threads = 0, KeyCost cost = {}) {
    std::array<Byte, saltSize> salt;
    fillRandom(salt);
    Bytes out(magic.begin(), magic.end());
    put(out, encryptedFlag, 1);
    put(out, file.size(), 8);
    append(out, salt);
    put(out, cost.memory, 4);
    put(out, cost.passes, 4);
    const Cipher cipher(out, password);

    const size_t parts = (file.size() + cryptPart - 1) / cryptPart;
    out.resize(static_cast<size_t>(encryptedSize(file.size())));
    inParallel(parts, threads, [&](size_t i) {
        const View part = file.subspan(i * cryptPart, std::min(cryptPart, file.size() - i * cryptPart));
        cipher.lock(i, part, std::span(out).subspan(encryptedHeaderSize + i * (cryptPart + sealSize), part.size() + sealSize));
    });
    return out;
}

inline std::expected<Bytes, std::string_view> decrypt(View in, const Secret& password, unsigned threads = 0) {
    if (!isEncrypted(in)) return std::unexpected("plik nie jest zaszyfrowany");
    Reader reader(in.subspan(4));
    const std::uint64_t size = reader.number(8);
    reader.take(saltSize);
    const std::uint64_t memory = reader.number(4), passes = reader.number(4);
    if (size > in.size() || encryptedSize(size) != in.size()) return std::unexpected("plik jest urwany albo uszkodzony");
    if (memory < 8 || memory > maxKeyCost.memory || passes < 1 || passes > maxKeyCost.passes) return std::unexpected("plik jest uszkodzony (koszt klucza)");

    const Cipher cipher(in.first(encryptedHeaderSize), password);
    Bytes out(static_cast<size_t>(size));
    std::atomic<bool> ok = true;
    inParallel((out.size() + cryptPart - 1) / cryptPart, threads, [&](size_t i) {
        const auto part = std::span(out).subspan(i * cryptPart, std::min(cryptPart, out.size() - i * cryptPart));
        if (!cipher.unlock(i, in.subspan(encryptedHeaderSize + i * (cryptPart + sealSize), part.size() + sealSize), part)) ok = false;
    });
    // Nie wiadomo, co z tego jest prawdą, bo z zewnątrz oba przypadki wyglądają tak samo.
    if (!ok) return std::unexpected("złe hasło albo plik został zmieniony");
    return out;
}

}  // namespace qoc
