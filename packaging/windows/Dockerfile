# Build environment for the Windows version, used from Linux.
# Contains the MinGW-w64 cross compiler, Qt 6.8 (Linux host tools and the
# Windows MinGW libraries) and OpenSSL built as a static Windows library.
FROM ubuntu:24.04

ARG QT_VERSION=6.8.3
ARG OPENSSL_VERSION=3.0.15

RUN apt-get update \
 && apt-get install -y --no-install-recommends \
      mingw-w64 cmake ninja-build make perl python3 python3-venv curl ca-certificates git zip \
      libglib2.0-0t64 libgl1 libegl1 libfontconfig1 libxkbcommon0 libdbus-1-3 \
 && rm -rf /var/lib/apt/lists/*

# Qt: host tools (moc, rcc, uic) for Linux, and the libraries for Windows.
RUN python3 -m venv /opt/aqt \
 && /opt/aqt/bin/pip install --no-cache-dir aqtinstall \
 && /opt/aqt/bin/aqt install-qt linux desktop ${QT_VERSION} linux_gcc_64 -O /opt/qt \
 && /opt/aqt/bin/aqt install-qt windows desktop ${QT_VERSION} win64_mingw -O /opt/qt \
 && rm -rf /opt/aqt

# OpenSSL for libssh2, static, so no OpenSSL DLLs need to be shipped.
RUN curl -fsSL https://github.com/openssl/openssl/releases/download/openssl-${OPENSSL_VERSION}/openssl-${OPENSSL_VERSION}.tar.gz \
      | tar xz -C /tmp \
 && cd /tmp/openssl-${OPENSSL_VERSION} \
 && ./Configure mingw64 --cross-compile-prefix=x86_64-w64-mingw32- --prefix=/opt/openssl --libdir=lib \
      no-shared no-tests \
 && make -j"$(nproc)" >/dev/null \
 && make install_sw >/dev/null \
 && rm -rf /tmp/openssl-${OPENSSL_VERSION}

ENV QT_HOST=/opt/qt/${QT_VERSION}/gcc_64 \
    QT_WINDOWS=/opt/qt/${QT_VERSION}/mingw_64 \
    OPENSSL_DIR=/opt/openssl
