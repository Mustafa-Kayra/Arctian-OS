#!/usr/bin/env bash
# Reproducible static-PIE x86-64 musl Ring-3 ELF64 build script for fetch (with mbedTLS)
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../../.." && pwd)"
CC="$REPO_ROOT/sdk/toolchain/arctian-cc"
MBEDTLS_DIR="$REPO_ROOT/third_party/mbedtls"
BUILD_DIR="${FETCH_BUILD_DIR:-/tmp/fetch_build}"
OUT_DIR="$REPO_ROOT/build/userland"
OUT_ELF="${1:-$OUT_DIR/fetch.elf}"

export PATH="$HOME/arctian-toolchain/host/bin:$PATH"

mkdir -p "$BUILD_DIR/obj" "$(dirname "$OUT_ELF")"

echo "[FETCH] 1/3 Building static libmbedtls.a in $BUILD_DIR..."

cat > "$BUILD_DIR/Makefile" <<EOF
CC := $CC
AR := ar
MBED_DIR := $MBEDTLS_DIR
OBJ_DIR := $BUILD_DIR/obj
CFLAGS := -O2 -w -ffunction-sections -fdata-sections \\
    -I\$(MBED_DIR)/include -I$SCRIPT_DIR \\
    -DMBEDTLS_USER_CONFIG_FILE=\"fetch_mbedtls_config.h\"

SRCS := \$(wildcard \$(MBED_DIR)/library/*.c)
OBJS := \$(patsubst \$(MBED_DIR)/library/%.c,\$(OBJ_DIR)/%.o,\$(SRCS))

all: $BUILD_DIR/libmbedtls.a

\$(OBJ_DIR)/%.o: \$(MBED_DIR)/library/%.c
	@mkdir -p \$(dir \$@)
	\$(CC) \$(CFLAGS) -c \$< -o \$@

$BUILD_DIR/libmbedtls.a: \$(OBJS)
	\$(AR) rcs \$@ \$^
EOF

make -C "$BUILD_DIR" -j4

echo "[FETCH] 2/3 Compiling fetch.c -> $OUT_ELF"
"$CC" -O2 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -I"$MBEDTLS_DIR/include" -I"$SCRIPT_DIR" \
    -DMBEDTLS_USER_CONFIG_FILE='"fetch_mbedtls_config.h"' \
    "$SCRIPT_DIR/fetch.c" "$BUILD_DIR/libmbedtls.a" -o "$OUT_ELF"
strip --strip-all "$OUT_ELF"

echo "[FETCH] 3/3 Verifying $OUT_ELF..."
SZ="$(stat -c%s "$OUT_ELF")"
INTERP="$(readelf -l "$OUT_ELF" | grep -c 'INTERP' || true)"
NEEDED="$(readelf -d "$OUT_ELF" 2>/dev/null | grep -c 'NEEDED' || true)"
TEXTREL="$(readelf -d "$OUT_ELF" 2>/dev/null | grep -c 'TEXTREL' || true)"

echo "[FETCH] fetch.elf: ${SZ} bytes | PT_INTERP=${INTERP} | NEEDED=${NEEDED} | TEXTREL=${TEXTREL}"
readelf -h "$OUT_ELF" | grep -E 'Class:|Type:|Machine:'

if [ "$INTERP" -ne 0 ] || [ "$NEEDED" -ne 0 ] || [ "$TEXTREL" -ne 0 ]; then
    echo "[FETCH] ERROR: fetch.elf is not a clean static-PIE ELF64!" >&2
    exit 1
fi
