#!/usr/bin/env python3
"""A5 kanıtı: masaüstünde 'Arctian Store' görünüyor mu?

QEMU açılır, giriş yapılır, QMP screendump alınır; görüntü
build/linux/test-store/screen.png olarak saklanır. Mağaza ikonunun
görev çubuğunda olup olmadığını betik iddia etmez — görüntü kanıttır.
"""
import os
import re
import select
import socket
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ISO = os.path.join(ROOT, "build/linux/arctian-linux-amd64.iso")
OUT = os.path.join(ROOT, "build/linux/test-store")
SHOT_PPM = os.path.join(OUT, "screen.ppm")
SHOT_PNG = os.path.join(OUT, "screen.png")


def main():
    os.makedirs(OUT, exist_ok=True)
    if not os.path.isfile(ISO):
        print(f"ISO yok: {ISO}", file=sys.stderr)
        return 1
    qmp_path = os.path.join(OUT, "qmp.sock")
    for f in (qmp_path, SHOT_PPM, SHOT_PNG):
        if os.path.exists(f):
            os.remove(f)

    cmd = ["qemu-system-x86_64", "-m", "2048", "-smp", "2",
           "-vga", "none", "-device", "virtio-gpu-pci",
           "-device", "virtio-keyboard-pci", "-device", "virtio-tablet-pci",
           "-cdrom", ISO, "-boot", "d", "-display", "none",
           "-serial", "stdio",
           "-qmp", f"unix:{qmp_path},server,nowait", "-no-reboot"]
    try:
        with open("/dev/kvm", "w"):
            pass
        cmd[1:1] = ["-enable-kvm", "-cpu", "host"]
    except Exception:
        cmd[1:1] = ["-cpu", "max"]

    print("[store] QEMU başlıyor...")
    proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT)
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
            if proc.poll() is not None or not pump(0.5):
                print(f"  [kaldi] {desc}", file=sys.stderr)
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
        time.sleep(10)

        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.settimeout(3.0)
        s.connect(qmp_path)
        s.recv(65536)
        s.sendall(b'{"execute":"qmp_capabilities"}\n')
        time.sleep(0.4)
        s.sendall(('{"execute":"screendump","arguments":{"filename":"%s"}}\n'
                   % SHOT_PPM).encode())
        time.sleep(0.8)
        try:
            resp = s.recv(65536).decode(errors="replace")
        except Exception:
            resp = ""
        s.close()
        if '"error"' in resp:
            print(f"[kaldi] screendump: {resp.strip()[:200]}", file=sys.stderr)
            return 1
        for _ in range(20):
            if os.path.isfile(SHOT_PPM) and os.path.getsize(SHOT_PPM) > 0:
                break
            time.sleep(0.25)
    finally:
        try:
            proc.kill()
        except Exception:
            pass

    if not os.path.isfile(SHOT_PPM):
        print("[kaldi] ekran görüntüsü alınamadı", file=sys.stderr)
        return 1
    from PIL import Image
    im = Image.open("file://" + SHOT_PPM) if False else Image.open(SHOT_PPM)
    im.convert("RGB").save(SHOT_PNG)
    print(f"[ok] ekran görüntüsü: {SHOT_PNG} ({im.size[0]}x{im.size[1]})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
