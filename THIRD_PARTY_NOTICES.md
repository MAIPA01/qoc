# Third party notices

Parts of other projects that go into the libraries and the program of QOC. Their licenses are in the `licenses` folder.

## Monocypher

- <https://monocypher.org>, version 4.0.3, by Loup Vaillant and others
- License: BSD-2-Clause or CC0-1.0, [licenses/monocypher-LICENSE.txt](licenses/monocypher-LICENSE.txt)
- Used for encryption: compiled into `qoc::crypt`, the library for C and the program, unless QOC is built with
  `QOC_ENABLE_ENCRYPTION=OFF`.

## mstd

- <https://github.com/MAIPA01/mstd>, version 3.3.1, by Patryk Antosik (MAIPA01)
- License: BSD 3-Clause License with Attribution Requirement, [licenses/mstd-LICENSE.txt](licenses/mstd-LICENSE.txt)
- Used by the library for C++; compiled into the library for C and the program.

## {fmt}

- <https://github.com/fmtlib/fmt>, version 12.1.0, by Victor Zverovich and {fmt} contributors
- License: MIT with an exception for compiled code, [licenses/fmt-LICENSE.txt](licenses/fmt-LICENSE.txt)
- Used through mstd; compiled into the library for C and the program.
