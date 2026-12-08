#!/usr/bin/env bash
# Arctian OS Linux ISO açılış testi (QEMU).
#
# Kullanım: scripts/test-qemu.sh [iso] [bios|uefi] [zamanaşımı-sn]
# Çıktı: serial log + systemd hedef durumu; açılış kanıtı olarak kullanılır.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ISO="${1:-$ROOT/build/linux/arctian-linux-amd64.iso}"
MODE="${2:-bios}"
TIMEOUT="${3:-420}"

[[ -f "$ISO" ]] || { echo "ISO yok: $ISO" >&2; exit 1; }
command -v qemu-system-x86_64 >/dev/null || {
	echo "qemu-system-x86 yok: sudo apt install qemu-system-x86 ovmf" >&2; exit 1; }

OUT_DIR="$ROOT/build/linux/test-$MODE"
mkdir -p "$OUT_DIR"
LOG="$OUT_DIR/serial.log"

KVM_ARGS=()
if [[ -w /dev/kvm ]]; then
	KVM_ARGS=(-enable-kvm -cpu host)
	echo "[kvm] /dev/kvm kullanılıyor."
else
	KVM_ARGS=(-cpu max)
	echo "[tcg] /dev/kvm yok — yazılım sanallaştırma (yavaş; zamanaşımı uzun tutun)."
fi

OVMF="/usr/share/OVMF/OVMF.fd"
[[ -f "$OVMF" ]] || OVMF="/usr/share/ovmf/OVMF.fd"

QEMU_ARGS=("${KVM_ARGS[@]}" -m 2048 -smp 2
	-cdrom "$ISO"
	-display none
	-serial "file:$LOG"
	-no-reboot
	-pidfile "$OUT_DIR/qemu.pid")

if [[ "$MODE" == "uefi" ]]; then
	[[ -f "$OVMF" ]] || { echo "OVMF bulunamadı: sudo apt install ovmf" >&2; exit 1; }
	QEMU_ARGS+=(-bios "$OVMF")
fi

echo "[test] $MODE açılışı başlatılıyor (${TIMEOUT}s zamanaşımı)..."
rm -f "$LOG"
qemu-system-x86_64 "${QEMU_ARGS[@]}" &
QEMU_PID=$!

OK=0
for ((i=0; i<TIMEOUT; i+=5)); do
	sleep 5
	if ! kill -0 "$QEMU_PID" 2>/dev/null; then
		echo "[test] QEMU sonlandı." >&2
		break
	fi
	# Kanıt ölçütü: systemd kullanıcı alanı arctian hostname'iyle açıldı.
	if grep -qE 'arctian (login:|systemd\[[0-9]+\]: Reached target)' "$LOG" 2>/dev/null \
		|| grep -q 'arctian login:' "$LOG" 2>/dev/null; then
		OK=1
		break
	fi
done

kill "$QEMU_PID" 2>/dev/null || true
wait "$QEMU_PID" 2>/dev/null || true

echo "---- serial.log (son 30 satır) ----"
tail -30 "$LOG" || true

if [[ $OK -eq 1 ]]; then
	echo "[GEÇTİ] $MODE açılışı: kullanıcı alanı 'arctian' olarak ayağa kalktı."
	exit 0
else
	echo "[KALDI] $MODE açılışı ${TIMEOUT}s içinde kullanıcı alanına ulaşmadı." >&2
	exit 1
fi
