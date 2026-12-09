#!/usr/bin/env bash
# Arctian OS Linux ISO derleyici (A1 aşaması).
#
# Tek komutla: bağımlılık denetimi → live-build (Debian Stable) → ISO
# bütünlük kontrolü → build/linux/arctian-linux-amd64.iso
#
# Kullanım: scripts/build-iso.sh [--clean]
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_DIR="$ROOT/build/linux"
ISO="$OUT_DIR/arctian-linux-amd64.iso"

if [[ "${1:-}" == "--clean" ]]; then
	cd "$ROOT/debian"
	sudo lb clean || true
	rm -f build.log binary.iso
	echo "[temiz] live-build çıktıları silindi."
	exit 0
fi

echo "[1/6] Bağımlılıklar denetleniyor..."
bash "$ROOT/scripts/check-deps.sh"

echo "[1.5/6] Arctian masaüstü .deb paketi üretiliyor..."
bash "$ROOT/scripts/build-arctian-deb.sh"
mkdir -p "$ROOT/debian/config/includes.chroot/root"
cp -f "$ROOT"/build/arctian-desktop_*_amd64.deb "$ROOT/debian/config/includes.chroot/root/arctian-desktop.deb"

echo "[2/6] Migrasyon belgeleri imaja kopyalanıyor..."
mkdir -p "$ROOT/debian/config/includes.chroot/usr/share/doc/arctian-migration"
cp "$ROOT/docs/migration/ANALIZ.md" "$ROOT/docs/migration/YOL-HARITASI.md" \
	"$ROOT/debian/config/includes.chroot/usr/share/doc/arctian-migration/"

cd "$ROOT/debian"

echo "[3/6] live-build konfigürasyonu..."
# lb build root ile koştuğundan ürettiği .build root sahipliğinde olur;
# konfigürasyon da tutarlı olsun diye root ile yenilenir.
sudo bash auto/config

# Önceki başarısız derlemeden kalan chroot mount'larını temizle; aksi halde
# lb build'in chroot yenilemesi /proc üzerindeki silinemez dosyalara takılır.
for m in proc sys dev/pts dev shm run; do
	mountpoint -q "$ROOT/debian/chroot/$m" && sudo umount -fl "$ROOT/debian/chroot/$m" || true
done

# Aşama işaretlerini temizle (cache korunur); yoksa lb build her şeyi
# "already done" deyip ISO üretmeden geçer.
sudo lb clean || true

echo "[4/6] ISO derleniyor (debootstrap + chroot + squashfs; 10-25 dk sürebilir)..."
sudo bash auto/build

echo "[5/6] Çıktı doğrulanıyor..."
ISO_SRC=""
for cand in live-image-amd64.hybrid.iso binary.hybrid.iso binary.iso; do
	[[ -s "$cand" ]] && { ISO_SRC="$cand"; break; }
done
if [[ -z "$ISO_SRC" ]]; then
	echo "HATA: ISO üretilmedi. debian/build.log dosyasına bakın." >&2
	exit 1
fi

mkdir -p "$OUT_DIR"
mv -f "$ISO_SRC" "$ISO"

# Bütünlük: xorriso medya okuma doğrulaması + sha256
xorriso -indev "$ISO" -check_media -- 2>&1 | tail -2
( cd "$OUT_DIR" && sha256sum "$(basename "$ISO")" > "$(basename "$ISO").sha256" )

echo "[6/6] Tamam."
echo "ISO      : $ISO"
echo "SHA-256  : $OUT_DIR/$(basename "$ISO").sha256"
ls -lh "$ISO"
