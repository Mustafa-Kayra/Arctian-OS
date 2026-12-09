#!/usr/bin/env bash
# Build bağımlılık denetimi (host: Ubuntu/Debian benzeri sistem).
set -euo pipefail

MISSING=()

need_cmd() {
	if ! command -v "$1" >/dev/null 2>&1; then
		MISSING+=("$2")
	fi
}

if [[ $EUID -ne 0 ]]; then
	if ! sudo -n true 2>/dev/null; then
		echo "HATA: sudo erişimi gerekli (live-build root ister)." >&2
		exit 1
	fi
fi

need_cmd lb   "live-build (Debian 20250814+ önerilir)"
need_cmd xorriso "xorriso"
need_cmd debootstrap "debootstrap"

if ! dpkg -s debian-archive-keyring >/dev/null 2>&1; then
	MISSING+=("debian-archive-keyring")
fi

# Masaüstü .deb paketi host'ta derlenir (build-arctian-deb.sh).
if ! command -v gcc >/dev/null 2>&1; then
	MISSING+=("gcc (build-essential)")
fi
if ! command -v pkg-config >/dev/null 2>&1; then
	MISSING+=("pkg-config")
fi
if ! pkg-config --exists sdl2 2>/dev/null; then
	MISSING+=("libsdl2-dev")
fi
if ! pkg-config --exists libdrm 2>/dev/null; then
	MISSING+=("libdrm-dev")
fi
# A3: compositor derlemesi
if ! pkg-config --exists wayland-server 2>/dev/null; then
	MISSING+=("libwayland-dev")
fi
if ! command -v wayland-scanner >/dev/null 2>&1; then
	MISSING+=("libwayland-bin")
fi
if ! pkg-config --exists xkbcommon 2>/dev/null; then
	MISSING+=("libxkbcommon-dev")
fi
if ! pkg-config --variable=pkgdatadir wayland-protocols >/dev/null 2>&1; then
	MISSING+=("wayland-protocols")
fi

if [[ ${#MISSING[@]} -gt 0 ]]; then
	echo "Eksik bağımlılıklar:" >&2
	printf '  - %s\n' "${MISSING[@]}" >&2
	echo "Kurulum: sudo apt install live-build xorriso debootstrap debian-archive-keyring build-essential pkg-config libsdl2-dev libdrm-dev libwayland-dev libwayland-bin libxkbcommon-dev wayland-protocols" >&2
	exit 1
fi

# Uyarı: Ubuntu deposundaki live-build (3.0~a57) GRUB2/UEFI desteklemez.
LB_VER="$(lb --version 2>/dev/null || true)"
if [[ "$LB_VER" == 3.0* ]]; then
	echo "HATA: Ubuntu live-build $LB_VER UEFI/GRUB2 desteklemiyor." >&2
	echo "Debian live-build kurun:" >&2
	echo "  curl -sO http://deb.debian.org/debian/pool/main/l/live-build/live-build_20250814_all.deb" >&2
	echo "  sudo dpkg -i --force-depends live-build_20250814_all.deb" >&2
	exit 1
fi

echo "Bağımlılıklar tamam (live-build $LB_VER)."
