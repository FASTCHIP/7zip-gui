Z-ZIP — FASTCHIP. https://github.com/FASTCHIP/z-zip

7-Zip 26.06, Igor Pavlov. LGPL-2.1-or-later, BSD, public-domain portions, unRAR restriction (Alexander Roshal): no development of a RAR-compatible archiver using the restricted code. See 7zip/License.txt, copying.txt and unRarLicense.txt. The installed application uses its own icon and help. Upstream reference files are excluded from release archives. https://www.7-zip.org/
Source: https://github.com/ip7z/7zip/releases/tag/26.06 (7z2606-src.tar.xz)

The extraction-only console self-extractors are 7-Zip 26.06 by Igor Pavlov. Linux: built locally from CPP/7zip/Bundles/SFXCon/makefile.gcc. Windows PE32 (x86), including use on x64 Windows with 32-bit app support: the unmodified 7zCon.sfx from the upstream 7z2606-x64.exe (SHA-256 9b697f65ecc2d9b0152f5ee96d72dde522a7827690349d9307935dacf40f42ec), renamed to 7zCon-26.06-x86.sfx, SHA-256 0aee2fc9478ca520068fc758d6b21854fd9993034a045364a8991e068080706c. Corresponding source and build files are in the same 7-Zip source archive, including CPP/7zip/Bundles/SFXCon/makefile. The bundled modules have no installer configuration. When redistributing generated executables retain upstream notices and make the corresponding extractor sources available.
Zstandard 1.6.0, Meta, BSD. https://github.com/facebook/zstd/releases/tag/v1.6.0
Brotli 1.2.0, Google, MIT. https://github.com/google/brotli/tree/v1.2.0
LZ4 1.10.0, Yann Collet, CLI GPL, library BSD. https://github.com/lz4/lz4/tree/v1.10.0
Lzip 1.25, Antonio Diaz Diaz, GPL. https://download.savannah.gnu.org/releases/lzip/lzip-1.25.tar.gz
AppImage only: type2-runtime, MIT, https://github.com/AppImage/type2-runtime/commit/fedfad51acc2860b2916a1eef32ba4a500ff31ef
Qt 5.15.18, The Qt Company and contributors. Dynamically loaded libraries from qtbase, qtsvg and qtwayland. See their license directories, including bundled third-party notices, and sources.txt for upstream commits and checksums. The source kit contains third_party/qt/*.tar.gz and packaging/qt.py. These components may be replaced by compatible builds in lib/ and plugins/. No restriction on reverse engineering for debugging such changes.
Fonts: DejaVu, Google Noto CJK and Noto Color Emoji. See individual license directories.
Microsoft Visual C++ 2015-2022 Runtime (vcruntime140, msvcp140, concrt140 and the Universal CRT) is redistributed app-locally with the Windows build under the Visual Studio Build Tools license; the DLL versions come from the installed MSVC redistributable and Windows SDK UCRT folders and are listed in standalone-manifest.txt.
NSIS 3.10, NSIS contributors, zlib/libpng license. Used to build the per-user Windows installer. https://nsis.sourceforge.io/
This is an independent project. Original work and brands remain with their respective owners.
