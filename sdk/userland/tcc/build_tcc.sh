#!/usr/bin/env bash
# Reproducible static x86-64 musl Ring-3 ELF64 build script for Tiny C Compiler (tcc)
# Outputs:
#   build/userland/tcc.elf          (stripped static x86-64 musl ELF64, PT_INTERP: 0, NEEDED: 0)
#   build/userland/tcc_sysroot/     (minimal musl headers + crt1.o/crti.o/crtn.o/libc.a/libtcc1.a)
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../../.." && pwd)"
TC="${ARCTIAN_TOOLCHAIN:-$HOME/arctian-toolchain}"
BUILD_DIR="${TCC_BUILD_DIR:-/tmp/tcc-build}"
OUT_DIR="$REPO_ROOT/build/userland"
OUT_ELF="$OUT_DIR/tcc.elf"
OUT_SYSROOT="$OUT_DIR/tcc_sysroot"
TCC_REPO="${TCC_REPO:-https://repo.or.cz/tinycc.git}"

if [ ! -f "$TC/env.sh" ]; then
    echo "[TCC] Arctian musl toolchain missing, running sdk/toolchain/build-toolchain.sh..."
    bash "$REPO_ROOT/sdk/toolchain/build-toolchain.sh"
fi
source "$TC/env.sh"

for tool in gcc ar strip readelf git make; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "[TCC] ERROR: missing host tool '$tool'" >&2
        exit 1
    fi
done

echo "[TCC] 1/5 Preparing tinycc source in $BUILD_DIR..."
if [ ! -d "$BUILD_DIR/.git" ]; then
    rm -rf "$BUILD_DIR"
    git clone --depth 1 "$TCC_REPO" "$BUILD_DIR"
else
    make -C "$BUILD_DIR" distclean >/dev/null 2>&1 || true
fi

echo "[TCC] 2/5 Assembling minimal musl sysroot -> $OUT_SYSROOT..."
rm -rf "$OUT_SYSROOT"
mkdir -p "$OUT_SYSROOT/include" "$OUT_SYSROOT/usr/include" "$OUT_SYSROOT/usr/lib"

MUSL_DEV_APK="$(ls -1 "$TC"/dl/musl-dev-*.apk 2>/dev/null | head -n1 || true)"
if [ -n "$MUSL_DEV_APK" ] && [ -f "$MUSL_DEV_APK" ]; then
    TMP_MUSL="$(mktemp -d)"
    tar -xzf "$MUSL_DEV_APK" -C "$TMP_MUSL" 2>/dev/null || true
    cp -a "$TMP_MUSL/usr/include/." "$OUT_SYSROOT/usr/include/"
    for f in crt1.o crti.o crtn.o libc.a libm.a libpthread.a libdl.a librt.a \
             libcrypt.a libutil.a libresolv.a libxnet.a libssp_nonshared.a; do
        if [ -f "$TMP_MUSL/usr/lib/$f" ]; then
            cp -a "$TMP_MUSL/usr/lib/$f" "$OUT_SYSROOT/usr/lib/$f"
        fi
    done
    rm -rf "$TMP_MUSL"
else
    cp -a "$ARCTIAN_SYSROOT/usr/include/." "$OUT_SYSROOT/usr/include/"
    for f in crt1.o crti.o crtn.o libc.a libm.a libpthread.a libdl.a librt.a \
             libcrypt.a libutil.a libresolv.a libxnet.a libssp_nonshared.a; do
        if [ -f "$ARCTIAN_SYSROOT/usr/lib/$f" ]; then
            cp -a "$ARCTIAN_SYSROOT/usr/lib/$f" "$OUT_SYSROOT/usr/lib/$f"
        fi
    done
fi

cp -a "$BUILD_DIR/include/." "$OUT_SYSROOT/include/"
cp -a "$BUILD_DIR/tcclib.h" "$OUT_SYSROOT/include/"
rm -f "$OUT_SYSROOT/include/tccdefs.h"

# Stage a POSIX-symlink-free sysroot on native Linux FS for building libtcc1.a
STAGE_SYSROOT="/tmp/tcc-sysroot-stage"
rm -rf "$STAGE_SYSROOT"
mkdir -p "$STAGE_SYSROOT"
cp -a "$OUT_SYSROOT/." "$STAGE_SYSROOT/"

echo "[TCC] 3/5 Configuring and building static musl tcc..."
WRAP_CC="/tmp/arctian-musl-static-cc"
cat > "$WRAP_CC" <<EOF
#!/usr/bin/env bash
set -euo pipefail
SYS="$ARCTIAN_SYSROOT"
GLIB="$ARCTIAN_GCC_LIB"
COMPILE_ONLY=0
HAS_OUT=0
[ \$# -eq 0 ] && COMPILE_ONLY=1
for a in "\$@"; do
    case "\$a" in
        -c|-S|-E|-M|-MM|-fsyntax-only|--version|-dumpversion|-dumpfullversion|-dumpmachine|-dumpspecs|-print-*|--help)
            COMPILE_ONLY=1
            ;;
        -o|-o*)
            HAS_OUT=1
            ;;
    esac
done
if [ "\$COMPILE_ONLY" -eq 0 ] && [ "\$HAS_OUT" -eq 0 ]; then
    for a in "\$@"; do
        case "\$a" in -v) COMPILE_ONLY=1 ;; esac
    done
fi
CFLAGS=(
    -m64 -fno-pie -no-pie -fno-stack-protector
    -nostdinc
    -isystem "\$GLIB/include"
    -isystem "\$SYS/usr/include"
)
if [ "\$COMPILE_ONLY" -eq 1 ]; then
    exec gcc "\${CFLAGS[@]}" "\$@"
else
    exec gcc "\${CFLAGS[@]}" \\
        -fno-use-linker-plugin \\
        -nostdlib -static -no-pie \\
        -Wl,-z,noexecstack \\
        "\$SYS/usr/lib/crt1.o" \\
        "\$SYS/usr/lib/crti.o" \\
        "\$GLIB/crtbeginT.o" \\
        "\$@" \\
        -L"\$SYS/usr/lib" -L"\$GLIB" \\
        -Wl,--start-group -lc -lgcc -lgcc_eh -Wl,--end-group \\
        "\$GLIB/crtend.o" \\
        "\$SYS/usr/lib/crtn.o"
fi
EOF
chmod +x "$WRAP_CC"

cd "$BUILD_DIR"
./configure \
    --cpu=x86_64 \
    --cc="$WRAP_CC" \
    --config-musl \
    --config-backtrace=no \
    --config-bcheck=no \
    --config-semlock=0 \
    --tccdir=/usr/lib/tcc \
    --sysincludepaths="{B}/include:{B}/usr/include:/usr/include" \
    --libpaths="{B}:{B}/usr/lib:/usr/lib" \
    --crtprefix="{B}:{B}/usr/lib:/usr/lib" \
    --extra-cflags="-static -O2 -DCONFIG_TCC_STATIC" \
    --extra-ldflags="-static"

make -j"$(nproc)" tcc
make -C lib XFLAGS="-B$STAGE_SYSROOT -I.."

mkdir -p "$OUT_DIR"
cp -f "$BUILD_DIR/tcc" "$OUT_ELF"
strip --strip-all "$OUT_ELF"
cp -f "$BUILD_DIR/libtcc1.a" "$OUT_SYSROOT/libtcc1.a"
cp -f "$BUILD_DIR/libtcc1.a" "$OUT_SYSROOT/usr/lib/libtcc1.a"

echo "[TCC] 4/5 Verifying $OUT_ELF..."
ls -lh "$OUT_ELF"
readelf -h "$OUT_ELF" | grep -E 'Class:|Type:|Machine:'
PT_INTERP_CNT="$(readelf -l "$OUT_ELF" | grep -c 'INTERP' || true)"
NEEDED_CNT="$(readelf -d "$OUT_ELF" 2>/dev/null | grep -c 'NEEDED' || true)"
echo "PT_INTERP: $PT_INTERP_CNT"
echo "NEEDED:    $NEEDED_CNT"
if [ "$PT_INTERP_CNT" -ne 0 ] || [ "$NEEDED_CNT" -ne 0 ]; then
    echo "[TCC] ERROR: expected static ELF with PT_INTERP=0 and NEEDED=0" >&2
    exit 1
fi

echo "[TCC] 5/5 Testing hello.c compilation with $OUT_ELF..."
TEST_DIR="/tmp/tcc-hello-test"
rm -rf "$TEST_DIR"
mkdir -p "$TEST_DIR"
cat > "$TEST_DIR/hello.c" <<'CEOF'
#include <stdio.h>
#include <stdint.h>

int main(int argc, char **argv) {
    uint64_t sum = 0;
    for (int i = 1; i <= 10; ++i) sum += (uint64_t)i;
    printf("Hello from Arctian TCC! argc=%d sum=%llu\n", argc, (unsigned long long)sum);
    return 0;
}
CEOF

# Note: run from native WSL /tmp copy if /mnt/c lacks +x, or chmod +x
cp -f "$OUT_ELF" "$TEST_DIR/tcc.elf"
chmod +x "$TEST_DIR/tcc.elf"
"$TEST_DIR/tcc.elf" -B"$OUT_SYSROOT" -static "$TEST_DIR/hello.c" -o "$TEST_DIR/hello"
chmod +x "$TEST_DIR/hello"
HELLO_OUT="$("$TEST_DIR/hello" testarg)"
echo "hello output: $HELLO_OUT"
readelf -h "$TEST_DIR/hello" | grep -E 'Class:|Type:|Machine:'
echo "hello PT_INTERP: $(readelf -l "$TEST_DIR/hello" | grep -c 'INTERP' || true)"
echo "hello NEEDED:    $(readelf -d "$TEST_DIR/hello" 2>/dev/null | grep -c 'NEEDED' || true)"
echo "sysroot sizes:"
du -sh "$OUT_SYSROOT" "$OUT_SYSROOT/include" "$OUT_SYSROOT/usr/include" "$OUT_SYSROOT/usr/lib"
ls -lh "$OUT_SYSROOT/libtcc1.a" "$OUT_SYSROOT/usr/lib/libc.a" "$OUT_SYSROOT/usr/lib/crt1.o" "$OUT_SYSROOT/usr/lib/crti.o" "$OUT_SYSROOT/usr/lib/crtn.o"
