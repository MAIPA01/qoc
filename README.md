# QOC – Quite OK Compression

Prosty i szybki format bezstratnej kompresji dowolnych danych, wzorowany na QOI. C++23, bez zewnętrznych bibliotek.

To wersja testowa. Format może się jeszcze zmienić, więc nie trzymaj w nim jedynej kopii ważnych plików.

## Budowanie

Potrzebny jest CMake 3.21, Ninja i Clang 19 albo nowszy.

    cmake --preset release
    cmake --build --preset release
    ctest --preset release

Program powstaje jako `build/release/src/qoc`. Wersję do debugowania daje preset `debug`, a trafia ona do `build/debug`.

Gdy `clang++` w systemie jest starszy niż 19, podaj nazwę nowszego: `cmake --preset release -DCMAKE_CXX_COMPILER=clang++-19`.

Pierwsza konfiguracja pobiera z internetu bibliotekę Monocypher do szyfrowania. Bez internetu dodaj `-DQOC_ENCRYPTION=OFF`.

Działa też GCC 14: `cmake -B build/gcc -DCMAKE_CXX_COMPILER=g++-14`. Sprawdzone na Linuksie, w Windows jeszcze nie.

## Użycie

    qoc compress   zdjecia zdjecia.qoc            # folder albo plik; krócej: c
    qoc compress   plik plik.qoc                  # szybko
    qoc compress   plik plik.qoc -m ultra         # najmniejszy wynik, najwolniej
    qoc list       zdjecia.qoc                    # krócej: l
    qoc decompress zdjecia.qoc gdzie              # krócej: d
    qoc decompress zdjecia.qoc gdzie -f zdjecia/kot.png

Tryby od najszybszego: `fast`, `high`, `max`, `ultra`. Wszystkie opcje: `qoc --help`.

## Pliki

| Plik | Co zawiera |
|---|---|
| `src/include/qoc/qoc.hpp` | format i rozpakowanie, czytaj od tego |
| `src/include/qoc/qoc_encode.hpp` | pakowanie |
| `src/include/qoc/qoc_archive.hpp` | foldery |
| `src/include/qoc/qoc_crypt.hpp` | szyfrowanie hasłem |
| `src/include/qoc/huffman.hpp` | skracanie bajtów kodami Huffmana, z dokładnym opisem |
| `src/include/qoc/bytes.hpp` | czytanie i pisanie liczb, suma kontrolna |
| `src/src/main.cpp` | program `qoc` |
| `tests/test.cpp` | testy; `qoc_test 30000` robi więcej losowych prób |
| `docs/` | specyfikacja po polsku i angielsku, logo |

## Szyfrowanie hasłem

    qoc compress zdjecia zdjecia.qoc -P

Program sam pyta o hasło, także przy `decompress` i `list`. Ze skryptu można je podać na wejściu: `echo hasło | qoc ...`. Zaszyfrowane jest wszystko, także nazwy plików. Widać tylko, że to plik QOC, i jego wielkość.

Klucz powstaje z hasła przez Argon2id (256 MiB pamięci, 3 przebiegi), a dane szyfruje XChaCha20-Poly1305. Oba bierzemy z biblioteki Monocypher. Zmieniony lub urwany plik zostanie odrzucony.

- **Zapomnianego hasła nie da się odzyskać.**
- Bezpieczeństwo zależy od hasła. Najlepsze jest kilka losowych słów.
- Wielkość archiwum zdradza, jak dobrze dane się spakowały. Nie pakuj razem swoich tajemnic i danych, które może podsunąć ktoś obcy.

## We własnym programie

    #include <qoc/qoc_encode.hpp>

    qoc::Settings s;
    s.level = qoc::Level::High;
    qoc::Bytes packed = qoc::encode(data, s);

    auto data = qoc::decode(packed);   // std::expected: dane albo opis błędu

Do samego rozpakowania wystarczy `qoc/qoc.hpp`. W CMake: `target_link_libraries(program PRIVATE qoc::qoc)`.

## How our encoder works

The file format is described in the [specification](docs/qoc-specification-en.pdf). It tells you how to read a file, but not how to make a small one. This section explains the choices our encoder makes. None of them are part of the format: any encoder that writes valid blocks is fine, and every file is decoded the same way. The code is in `src/include/qoc/qoc_encode.hpp`.

### 1. Choose the settings

The data is cut into pieces of 1 MB (2 MB in `fast` and `high`). For each piece the encoder looks for the best unit, filter and step:

1. Take a small sample: 4 slices of 8 KB, spread evenly over the piece.
2. Pack the sample in `fast` mode with units of 1, 2, 3, 4 and 8 bytes.
3. Look for a step: test distances of up to 8192 units and count how often a unit differs only slightly from the one that far back. In an image this finds the pixel above.
4. Try the step, the x86 filter and the delta filter. The delta stride is the distance of 1 to 64 bytes with the smallest average difference; the step found above is tried as well.
5. If the best unit is 3 or 4 bytes, try the unit byte filter: subtract one byte of each unit from the two next to it, and then also the unit one step back. If delta with an even stride wins, try 16-bit prediction, which guesses each number from the two before it.
6. If the best results are close, compare up to 3 of them again on a larger sample: 8 slices of 32 KB (16 KB in `fast`).

The encoder never looks at the type, name or header of a file. Every filter is only an operation on bytes, and the one that makes the sample smallest wins. The unit byte filter often wins for pixels and 16-bit prediction for sound, but the encoder does not know that. File extensions only decide the order of files in a folder.

A piece that is mostly a distant repeat of earlier data goes back to the default unit without a filter, because a filter would change its bytes and they would no longer match. The sample cannot show that either.

Anything other than the default unit without a filter must win by at least 3%, because samples can mislead. The x86 filter needs 11%: it breaks long repeats between similar programs, and a sample cannot show that.

### 2. Split into chunks

A new chunk starts with an empty memory for short repeats, so splitting has a price. A piece joins the previous area if that area's settings are at most about 6% worse for it than its own. Areas larger than the chunk limit are then split into equal parts, so that all threads get the same amount of work. The limit is 4 MB, or 8 MB for `ultra` and for folders in `fast`.

Except in `fast`, chunks are linked: a chunk may copy from the chunks before it, up to 256 MB at a time. This keeps many threads busy without losing distant repeats. Distances take 1, 2 or 4 bytes.

### 3. Find repeats

| Mode | How it searches |
|---|---|
| `fast` | one hash table that remembers the last place with the same first bytes; takes growing steps when nothing matches |
| `high` | tables for the first 3, 4 and 8 bytes, plus links to up to 16 older places; also takes growing steps, but later than `fast` |
| `max` | the same kind of tables, but larger; what makes it better is mostly how it chooses the blocks (step 4) |
| `ultra` | a binary tree sorted by content, up to 24 steps deep; it also covers the last 2 MB before the chunk |

These searches only look inside one chunk. Long repeats from earlier chunks are found by a separate, very fast pass over all linked chunks. It remembers about every fourth place, chosen by content instead of position, so two copies of the same data always share remembered places. In a folder, files are sorted by extension, which puts similar data close together.

Walking down the tree compares the current data with places that are more and more similar, so long matches are found in a few steps. Most of that time is spent waiting for memory. The encoder therefore runs 32 searches at once and advances them in turn. Two searches in the same tree never overlap.

### 4. Choose the blocks

`fast` and `high` are greedy: at each position they take the block that saves the most bytes. A block that interrupts DATA must save one more byte, because DATA has to start again afterwards. `high` also looks one unit ahead: if a better block starts there, one more unit goes to DATA and the better block is taken. This is skipped for units of 3 bytes or more and for copies with a remembered distance.

`max` and `ultra` look for the cheapest sequence of blocks, like the shortest route on a map. Positions are cities, blocks are roads, and the length of a road is its cost in bits:

1. Pack the chunk in `fast` mode and count the bytes in each stream. A frequent byte is cheap, a rare one is expensive.
2. Go through the data in windows of 16384 units. At each position try DATA, DIFF, COPY with one of the two remembered distances and every COPY the search finds, also shortened ones. Keep only the cheapest way to reach each position.
3. Read the best route backwards and write its blocks.
4. Count the bytes just written and update the costs, so they follow the data. Older counts slowly fade.

A copy of 64 units or more is taken at once without trying shorter ones. Positions that are not cheaper to reach than the next one are skipped; `max` also skips those that are up to 2 bits cheaper.

### 5. Shorten the bytes

The parts of the blocks go to separate streams, and each stream is packed with Huffman codes in portions of 65536 bytes. The exact layout is in the specification, and `huffman.hpp` explains how the codes work. If a chunk does not get smaller, it is stored unchanged. An earlier version used rANS here. It made files up to 2% smaller, but unpacked the streams three times slower.

New units go to one stream or to 16, chosen by the same byte of the previous unit. Neighbouring pixels and sound samples are similar, so each of the 16 streams holds bytes close to each other. The encoder estimates both sizes. Reading from 16 streams is slower, so `fast` and `high` use them only when the whole chunk gets at least 2% smaller.

### Unpacking on many cores

Each chunk is unpacked by one thread. `fast` does not link chunks, so all of them can be unpacked at once. In linked chunks a copy from the end of an earlier chunk would make a thread wait until that chunk is almost finished. `high` and `max` therefore leave out copies that would mean waiting for more than a quarter of a chunk, unless they cover more than 5% of the chunk. Files grow by about 1%, but according to our simulation unpacking on 4 or more cores becomes 2 to 3 times faster than on one, instead of 1.3 times. `ultra` takes every copy it finds, so it gains little from more cores.

### How it compares with other programs

Nine test inputs together: code, a program, records, photos, music, raw video and three folders. One thread, folders packed with `tar` for the programs that need it.

| Program | Packed size | Packing | Unpacking |
|---|---|---|---|
| lz4 -9 | 47.7% | 29 MB/s | 905 MB/s |
| zstd -3 | 38.9% | 189 MB/s | 770 MB/s |
| zstd -9 | 34.7% | 55 MB/s | 749 MB/s |
| zstd -19 --long=27 | 30.1% | 2.2 MB/s | 514 MB/s |
| brotli -9 | 31.6% | 3.8 MB/s | 283 MB/s |
| xz -6 | 28.0% | 2.1 MB/s | 68 MB/s |
| RAR solid | 26.5% | 7.2 MB/s | 181 MB/s |
| **qoc fast** | 32.4% | 48 MB/s | 308 MB/s |
| **qoc high** | 26.3% | 20 MB/s | 357 MB/s |
| **qoc max** | 24.8% | 8.3 MB/s | 329 MB/s |
| **qoc ultra** | 24.0% | 4.2 MB/s | 326 MB/s |

The advantage comes from raw pixels, sound, video and records. For code `zstd -19` makes smaller files (17.0% against 20.1% for `qoc high` and 17.3% for `qoc ultra`) and unpacks faster. On the three folders `zstd -19 --long=27` and `qoc ultra` are close: 27.3%, 31.9% and 15.9% against 27.5%, 32.1% and 16.3%. A format made for one kind of data also wins: FLAC packs the test music to 33%, `qoc high` to 45%.

### Where the time goes

Share of the packing time, measured on a folder with Python code, libraries and fonts (matplotlib, 24 MB) on one thread:

| Step | `fast` | `high` | `max` | `ultra` |
|---|---|---|---|---|
| Choose the settings | 24% | 16% | 18% | 10% |
| Find repeats and choose the blocks | 58% | 66% | 70% | 84% |
| of which: walking down the tree | – | – | – | 57% |
| Find distant repeats | – | 11% | 5% | 2% |
| Huffman codes | 13% | 4% | 2% | 1% |
| Everything else | 5% | 3% | 5% | 3% |

### What makes the file small

How many percentage points the packed size grows in `high` when one element is switched off:

| Element | Code | Program | Photos | Music (WAV) | Raw video | Folder |
|---|---|---|---|---|---|---|
| Size with everything | 20.1% | 35.1% | 51.0% | 45.4% | 21.0% | 30.5% |
| Huffman codes | +4.3 | +7.8 | +14.0 | +13.0 | +4.8 | +5.7 |
| Filters | 0 | +5.8 | +4.6 | +32.0 | 0 | 0 |
| Linked chunks | +0.3 | +0.3 | 0 | 0 | +8.4 | +1.4 |
| 16 streams for new units | 0 | +0.9 | +3.3 | +2.7 | +0.8 | +0.1 |
| DIFF | 0 | 0 | +3.4 | +0.8 | +1.2 | 0 |
| COPY2 | +0.1 | +0.5 | 0 | 0 | +0.1 | +0.4 |

### What the packed file consists of

| Part | Code | Program | Photos | Music (WAV) | Raw video | Folder |
|---|---|---|---|---|---|---|
| First bytes of blocks, lengths | 31% | 22% | 5% | 5% | 19% | 22% |
| Distances | 57% | 27% | 0% | 33% | 7% | 28% |
| Differences (DIFF) | 0% | 0% | 61% | 16% | 58% | 1% |
| New bytes (DATA) | 12% | 50% | 34% | 46% | 16% | 49% |
