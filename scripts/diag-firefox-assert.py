#!/usr/bin/env python3
"""Firefox ESR çökmesinin gerekçesini (assert mesajı) yakalar.

Firefox'u çökme raporlayıcı AÇIK olarak çalıştırır; segfault sonrası
minidump'ın .extra dosyasındaki "Assertion failure: ..., at dosya:satır"
kaydını ve Firefox'un kendi stderr satırlarını serial'e basar.
Sonuç uydurulmaz; serial.log kanıt olarak kalır.
"""
import os
import re
import select
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ISO = os.path.join(ROOT, "build/linux/arctian-linux-amd64.iso")
OUT = os.path.join(ROOT, "build/linux/diag-assert")
LOG = os.path.join(OUT, "serial.log")

RUN = r""". /etc/profile >/dev/null 2>&1
export HOME=/home/arctian
rm -rf /home/arctian/.config/mozilla/firefox/*/minidumps 2>/dev/null
MOZ_ENABLE_WAYLAND=1 arctian-wl-run firefox-esr --no-remote about:blank > /tmp/ff.log 2>&1 &
FFPID=$!
sleep 22
kill -0 $FFPID 2>/dev/null && echo "FF: calisiyor" || { wait $FFPID; echo "FF: cikti=$?"; }
echo "--- stderr (wayland disi) ---"
grep -av '^\[' /tmp/ff.log | head -12
echo "--- extra dosyasi ---"
EX=$(find /home/arctian/.config/mozilla -name '*.extra' | head -1)
echo "$EX"
echo "--- extra anahtarlari ---"
tr '\0' '\n' < "$EX" 2>/dev/null | grep -a -E 'Assertion|Reason|Signature|^[A-Za-z]+=' | head -20
"""


def main():
    os.makedirs(OUT, exist_ok=True)
    if not os.path.isfile(ISO):
        print(f"ISO yok: {ISO}", file=sys.stderr)
        return 1
    if os.path.exists(LOG):
        os.remove(LOG)

    cmd = ["qemu-system-x86_64", "-m", "4096", "-smp", "2",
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

    print("[ff-assert] QEMU başlıyor...")
    proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT)
    raw = open(LOG, "wb")
    buf = b""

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
        time.sleep(3)

        send("cat > /tmp/ffassert.sh <<'ARCTIAN_EOF'")
        time.sleep(0.4)
        for line in RUN.splitlines():
            send(line)
            time.sleep(0.18)
        send("echo TANI-SON-$(date +%s)")
        time.sleep(0.3)
        send("ARCTIAN_EOF")
        if expect([r"arctian@arctian:~\$ "], 30, "betik yazıldı") is None:
            return 1

        print("[ff-assert] Firefox çökme raporlayıcı açık çalıştırılıyor...")
        send("sh /tmp/ffassert.sh")
        if expect([r"TANI-SON-1[0-9]{9}"], 240, "assert tanılaması") is None:
            return 1
        pump(3)
    finally:
        raw.close()
        try:
            proc.kill()
        except Exception:
            pass

    text = open(LOG, "rb").read().decode(errors="replace")
    text = re.sub(r"\x1b\[[0-9;?]*[a-zA-Z]", "", text)
    lines = text.splitlines()
    end = None
    for n, line in enumerate(lines):
        if re.match(r"^TANI-SON-1[0-9]{9}$", line.strip()):
            end = n
    if end is None:
        print("[ff-assert] işaret satırı bulunamadı", file=sys.stderr)
        return 1
    start = max(0, end - 80)
    print("\n===== ASSERT ÇIKTISI =====")
    print("\n".join(lines[start:end + 1])[:8000])
    return 0


if __name__ == "__main__":
    sys.exit(main())
