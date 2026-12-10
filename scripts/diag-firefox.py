#!/usr/bin/env python3
"""Firefox ESR neden çöküyor: serial üzerinden tanılama koşusu.

ISO açılır, giriş yapılır, firefox-esr Wayland istemcisi olarak
WAYLAND_DEBUG=1 ile başlatılır. Sonra:
  * çıkış kodu ve çalışma süresi,
  * çekirdek günlüğündeki segfault/trap satırı (hangi kütüphane),
  * Wayland izinin son satırları (hangi protokol çağrısında öldü),
  * minidump dizini içeriği
serial'e basılır. Sonuç uydurulmaz; serial.log kanıt olarak kalır.
"""
import os
import re
import select
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ISO = os.path.join(ROOT, "build/linux/arctian-linux-amd64.iso")
OUT = os.path.join(ROOT, "build/linux/diag-firefox")
LOG = os.path.join(OUT, "serial.log")

RUN = os.environ.get("FF_RUN", """. /etc/profile >/dev/null 2>&1
export HOME=/home/arctian
ulimit -c unlimited
sysctl -w kernel.core_pattern='/tmp/core.%p' >/dev/null 2>&1
dmesg -c >/dev/null 2>&1
rm -rf /home/arctian/.mozilla/firefox/Crash\\ Reports /home/arctian/.mozilla/firefox/*/minidumps 2>/dev/null
MOZ_ENABLE_WAYLAND=1 MOZ_CRASHREPORTER_DISABLE=1 WAYLAND_DEBUG=1 \
  arctian-wl-run firefox-esr --no-remote about:blank > /tmp/ff.log 2>&1 &
FFPID=$!
sleep 25
if kill -0 $FFPID 2>/dev/null; then echo "FF-DURUM: calisiyor"; else
  wait $FFPID; echo "FF-DURUM: cikti kod=$?"
fi
echo "--- surec ---"
pgrep -c firefox-esr || echo "firefox yok"
echo "--- dmesg ---"
dmesg | tail -25
echo "--- ff.log ilk 40 ---"
head -40 /tmp/ff.log
echo "--- ff.log son 40 ---"
tail -40 /tmp/ff.log
echo "--- compositor gunlugu ---"
journalctl -u arctian-desktop --no-pager 2>/dev/null | tail -14
echo "--- minidump ---"
find /home/arctian/.config/mozilla -name "*.extra" 2>/dev/null | head -3
echo "--- core ---"
ls -la /tmp/core.* 2>/dev/null | head -3
echo "TANI-BITTI-$(date +%s)"
""")


def main():
    os.makedirs(OUT, exist_ok=True)
    if not os.path.isfile(ISO):
        print(f"ISO yok: {ISO}", file=sys.stderr)
        return 1
    if os.path.exists(LOG):
        os.remove(LOG)

    cmd = ["qemu-system-x86_64", "-m", "3072", "-smp", "2",
           "-vga", "none", "-device", "virtio-gpu-pci",
           "-device", "virtio-keyboard-pci", "-device", "virtio-tablet-pci",
           "-cdrom", ISO, "-boot", "d", "-display", "none",
           "-serial", "stdio", "-no-reboot"]
    try:
        with open("/dev/kvm", "w"):
            pass
        cmd[1:1] = ["-enable-kvm", "-cpu", "host"]
    except Exception:
        cmd[1:1] = ["-cpu", "max"]

    print("[ff-diag] QEMU başlıyor...")
    proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT)
    logf = open(LOG, "wb")
    buf = b""
    raw = open(os.path.join(OUT, "qemu-serial.log"), "wb")

    def pump(dur=0.25):
        nonlocal buf
        end = time.time() + dur
        while time.time() < end:
            r, _, _ = select.select([proc.stdout], [], [],
                                    max(0.05, end - time.time()))
            if not r:
                return True
            chunk = os.read(proc.stdout.fileno(), 4096)
            if not chunk:
                return False
            buf += chunk
            raw.write(chunk)
            raw.flush()
            logf.write(chunk)
            logf.flush()
        return True

    def expect(patterns, timeout, desc):
        nonlocal buf
        deadline = time.time() + timeout
        rx = [re.compile(p.encode()) for p in patterns]
        while time.time() < deadline:
            for r in rx:
                m = r.search(buf)
                if m:
                    buf = buf[m.end():]
                    print(f"  [ok] {desc}")
                    return True
            if proc.poll() is not None:
                print(f"  [kaldi] {desc}", file=sys.stderr)
                return None
            if not pump(0.5):
                print(f"  [kaldi] {desc}: EOF", file=sys.stderr)
                return None
        print(f"  [kaldi] {desc}: zaman aşımı", file=sys.stderr)
        return None

    def send(line):
        proc.stdin.write(line.encode() + b"\n")
        proc.stdin.flush()

    try:
        if expect([r"login:"], 420, "login istemi") is None:
            return 1
        send("arctian")
        if expect([r"(Password|Parola):"], 60, "parola") is None:
            return 1
        send("live")
        if expect([r"arctian@arctian:~\$ "], 90, "kabuk") is None:
            return 1
        time.sleep(4)

        print("[ff-diag] firefox-esr başlatılıyor (WAYLAND_DEBUG=1)...")
        for line in RUN.rstrip("\n").split("\n"):
            send(line)
            time.sleep(0.12)
        if expect([r"TANI-BITTI-1[0-9]{9}"], 180, "tanılama çıktısı") is None:
            print("[ff-diag] tanılama tamamlanmadı; serial.log'a bak", file=sys.stderr)
            return 1
        pump(2)
    finally:
        logf.close()
        raw.close()
        try:
            proc.kill()
        except Exception:
            pass

    text = open(LOG, "rb").read().decode(errors="replace")
    lines = text.splitlines()
    end = None
    for n, line in enumerate(lines):
        if re.match(r"^TANI-BITTI-1[0-9]{9}$", line.strip()):
            end = n
    if end is None:
        print("\n[ff-diag] işaret satırı bulunamadı", file=sys.stderr)
        return 1
    start = max(0, end - 140)
    print("\n===== TANILAMA ÇIKTISI =====")
    print("\n".join(lines[start:end + 1])[:9000])
    return 0


if __name__ == "__main__":
    sys.exit(main())
