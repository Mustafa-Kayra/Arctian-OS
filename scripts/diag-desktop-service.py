#!/usr/bin/env python3
"""Canlı ISO'da arctian-desktop servisinin durumunu serial üzerinden sorgular."""
import os
import re
import select
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ISO = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build/linux/arctian-linux-amd64.iso")
LOG = os.path.join(ROOT, "build/linux/test-gui/serial.log")
OUT = os.path.join(ROOT, "build/linux/test-gui")


def main():
    os.makedirs(OUT, exist_ok=True)
    cmd = ["qemu-system-x86_64", "-m", "2048", "-smp", "2",
           "-vga", "none",
           "-device", "virtio-gpu-pci",
           "-device", "virtio-keyboard-pci", "-device", "virtio-tablet-pci",
           "-cdrom", ISO, "-boot", "d", "-display", "none",
           "-serial", "stdio", "-no-reboot"]
    try:
        with open("/dev/kvm", "w"):
            pass
        cmd[1:1] = ["-enable-kvm", "-cpu", "host"]
    except Exception:
        cmd[1:1] = ["-cpu", "max"]

    proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT)
    logf = open(LOG, "wb")
    start = time.time()
    buf = b""

    def pump(dur=0.25):
        nonlocal buf
        end = time.time() + dur
        while time.time() < end:
            r, _, _ = select.select([proc.stdout], [], [], max(0.05, end - time.time()))
            if not r:
                return True
            chunk = os.read(proc.stdout.fileno(), 4096)
            if not chunk:
                return False
            buf += chunk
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

    print("[diag] QEMU başlıyor...")
    try:
        if expect([r"login:"], 420, "login istemi") is None:
            return 1
        time.sleep(0.5)
        send("arctian")
        if expect([r"(Password|Parola):"], 30, "parola") is None:
            return 1
        time.sleep(0.5)
        send("live")
        if expect([r"arctian@arctian:~\$ "], 60, "kabuk") is None:
            return 1
        send("HOME=/home/arctian GDK_BACKEND=wayland MOZ_DISABLE_CONTENT_SANDBOX=1 "
     "MOZ_DISABLE_GMP_SANDBOX=1 MOZ_DISABLE_RDD_SANDBOX=1 "
     "arctian-wl-run firefox-esr --no-remote about:blank > /tmp/ff.log 2>&1 & "
     "sleep 60; echo '--- pencereler:'; sudo journalctl -u arctian-desktop --no-pager -n 25 | grep -E 'pencere:' | tail -5; echo '--- ff:'; head -6 /tmp/ff.log")
        pump(75)
        i = buf.rfind(b"arctian@arctian")
        print("---- servis durumu ----")
        print(buf[max(0, i - 3500):].decode(errors="replace"))
        return 0
    finally:
        try:
            send("poweroff")
        except Exception:
            pass
        time.sleep(3)
        proc.kill()
        logf.close()


if __name__ == "__main__":
    sys.exit(main())
