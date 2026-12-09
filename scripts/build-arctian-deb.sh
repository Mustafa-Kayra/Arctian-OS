#!/usr/bin/env bash
# Arctian masaüstünü Debian .deb paketi olarak üretir (canlı ISO'ya gömülür).
#
# Kanıt amacıyla kilit ekranı atlanır (ARCTIAN_DEBUG_BOOT): gerçek kilit
# ekranı oturum akışı A5/A6'da doğrulanır. Binary Ubuntu'da derlendiği için
# Debian trixie (daha yeni glibc) üzerinde de çalışır.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VERSION="$(python3 -c "import json;print(json.load(open('$ROOT/version.json'))['version'])")"
STAGE="$ROOT/build/deb/arctian-desktop_${VERSION}_amd64"
OUT_DEB="$ROOT/build/arctian-desktop_${VERSION}_amd64.deb"

echo "[deb] host binary derleniyor..."
make -C "$ROOT/linux/desktop-host" clean >/dev/null
make -C "$ROOT/linux/desktop-host" -j4 >/dev/null

echo "[deb] paket ağacı hazırlanıyor: $STAGE"
rm -rf "$STAGE" "$OUT_DEB"
mkdir -p "$STAGE/DEBIAN" \
	"$STAGE/usr/bin" \
	"$STAGE/lib/systemd/system" \
	"$STAGE/usr/share/doc/arctian-desktop"

cp "$ROOT/build/host/arctian-desktop" "$STAGE/usr/bin/"
make -C "$ROOT/linux/desktop-host" wltoy >/dev/null
cp "$ROOT/build/host/wltoy" "$STAGE/usr/bin/arctian-wltest"
cp "$ROOT/packaging/arctian-desktop.service" "$STAGE/lib/systemd/system/"
cp "$ROOT/packaging/arctian-wl-run" "$STAGE/usr/bin/arctian-wl-run"
chmod 0755 "$STAGE/usr/bin/arctian-wl-run"
cp "$ROOT/docs/migration/ANALIZ.md" "$ROOT/docs/migration/YOL-HARITASI.md" \
	"$STAGE/usr/share/doc/arctian-desktop/"

cat > "$STAGE/DEBIAN/control" <<EOF
Package: arctian-desktop
Version: ${VERSION}-linux
Section: x11
Priority: optional
Architecture: amd64
Depends: libsdl2-2.0-0, libdrm2, libwayland-server0, libwayland-client0, libxkbcommon0
Maintainer: Arctian OS Project <arctian@localhost>
Homepage: https://github.com/Mustafa-Kayra/Arctian-OS
Description: Arctian OS Liquid Glass masaüstü kabuğu (Linux portu)
 LVGL tabanlı Liquid Glass masaüstü: üst panel, dock, Başlat menüsü,
 hızlı ayarlar, pencereli masaüstü ve gömülü uygulamalar.
 SDL2 KMSDRM arka ucuyla doğrudan donanım/makine ekranına açılır.
EOF

cp "$ROOT/packaging/DEBIAN-postinst" "$STAGE/DEBIAN/postinst"
chmod 755 "$STAGE/DEBIAN/postinst" "$STAGE/usr/bin/arctian-desktop"

echo "[deb] dpkg-deb --build"
dpkg-deb --build "$STAGE" "$OUT_DEB" >/dev/null
ls -lh "$OUT_DEB"
echo "[deb] tamam: $OUT_DEB"
