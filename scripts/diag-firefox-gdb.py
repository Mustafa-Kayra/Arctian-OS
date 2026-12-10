#!/usr/bin/env python3
"""Firefox çökmesinin sembol çözümü için gdb koşusu.

ISO açılır, giriş yapılır; tanılama betiği VM içine heredoc ile yazılır.
gdb kurulur, firefox-esr gdb altında çalıştırılır ve segfault anındaki
$pc için `info symbol` ile en yakın sembol, çevresi ve arka iz alınır.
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
OUT = os.path.join(ROOT, "build/linux/diag-gdb")
LOG = os.path.join(OUT, "serial.log")

BODY = r"""#!/bin/sh
. /etc/profile >/dev/null 2>&1
export HOME=/home/arctian
sudo -n true || { echo "sudo yok"; exit 1; }
DEBIAN_FRONTEND=noninteractive sudo -n apt-get install -y -qq --no-install-recommends gdb >/tmp/gdbinst.log 2>&1
echo "apt-gdb=$?"
sudo -n apt-get clean >/dev/null 2>&1
cat > /tmp/g.cmd <<'GDBEOF'
set pagination off
set confirm off
run
printf "== pc sembolu ==\n"
info symbol $pc
x/6i $pc
printf "== bt ==\n"
bt 10
printf "== kare sembolleri ==\n"
frame 1
info symbol $pc
frame 2
info symbol $pc
frame 3
info symbol $pc
frame 4
info symbol $pc
frame 5
info symbol $pc
GDBEOF
ulimit -c unlimited
MOZ_ENABLE_WAYLAND=1 MOZ_CRASHREPORTER_DISABLE=1 arctian-wl-run gdb -batch -nx -x /tmp/g.cmd --args firefox-esr --no-remote about:blank > /tmp/gdb.log 2>&1
echo "--- gdb.log son 50 ---"
tail -50 /tmp/gdb.log
"""


def main():
    os.makedirs(OUT, exist_ok=True)
    if not os.path.isfile(ISO):
        print(f"ISO yok: {ISO}", file=sys.stderr)
        return 1
    if os.path.exists(LOG):
        os.remove(LOG)

    cmd = ["qemu-system-x86_64", "-m", "8192", "-smp", "2",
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

    print("[ff-gdb] QEMU başlıyor...")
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

        send("cat > /tmp/ffdiag.sh <<'ARCTIAN_EOF'")
        time.sleep(0.4)
        for line in BODY.splitlines():
            send(line)
            time.sleep(0.18)
        send("ARCTIAN_EOF")
        if expect([r"arctian@arctian:~\$ "], 30, "betik yazıldı") is None:
            return 1

        print("[ff-gdb] gdb kuruluyor, Firefox gdb altında çalışıyor...")
        send("sh /tmp/ffdiag.sh; echo ISLEM_SONU_$(echo x | wc -c)")
        if expect([r"ISLEM_SONU_2"], 900, "gdb koşusu") is None:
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
        if "ISLEM_SONU_2" in line.strip():
            end = n
    if end is None:
        print("[ff-gdb] işlem sonu bulunamadı", file=sys.stderr)
        return 1
    start = max(0, end - 100)
    print("\n===== GDB ÇIKTISI =====")
    print("\n".join(lines[start:end + 1])[:9000])
    return 0


if __name__ == "__main__":
    sys.exit(main())
