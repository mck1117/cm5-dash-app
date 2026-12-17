# qrcodegen

Project Nayuki's QR Code generator library, C++ version: `qrcodegen.hpp` and `qrcodegen.cpp` as
published, unmodified (MIT License, in each file's header).

- Upstream: https://github.com/nayuki/QR-Code-generator (`cpp/`)
- Commit: 9a217d443937f60cc56c1458c39a211d7f2d3af5

Vendored rather than a submodule: it's two files. Built as its own static library (`CMakeLists.txt`)
without the project's warning flags, and used only through `src/ui/qr.h`.
