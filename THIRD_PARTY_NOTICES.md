# Componenti di terze parti

## SSPI (progetto originale)
Logica di ricerca, struttura della coda e dell'interfaccia derivate da SSPI PS4
(https://github.com/Xyhlo/SSPI), licenza MIT, Copyright (c) 2026 Game Search contributors.
Il logo a cartuccia proviene dallo stesso repository.

## Inter
Font Inter di Rasmus Andersson, SIL Open Font License 1.1 (https://rsms.me/inter/).
I glifi sono pre-renderizzati in `source/font_data.c`.

## jpgd (JPEG decoder)
`source/jpgd.cpp`, `source/jpgd.h`, `source/jpgd_idct.h` — Copyright (c) Rich Geldreich,
licenza MIT (https://github.com/richgel999/jpeg-compressor). Usato solo per decodificare le copertine JPEG.

## QR Code generator
`source/qrcodegen.c` / `source/qrcodegen.h` — Copyright (c) Project Nayuki, licenza MIT
(https://www.nayuki.io/page/qr-code-generator-library).

## Certificati CA
`pkgfiles/USRDIR/cacert.pem` dal pacchetto certifi (Mozilla CA bundle), Mozilla Public License 2.0.

## Librerie collegate al momento della compilazione
- PSL1GHT (MIT) e ps3libraries: libcurl (licenza curl), polarssl (GPL-2.0 / Apache-2.0 secondo la versione),
  zlib (zlib), libzip (BSD-3-Clause), unrar (licenza UnRAR: solo estrazione), un7zip / LZMA SDK (dominio pubblico).
- Toolchain precompilata: https://github.com/bucanero/ps3toolchain
