#!/usr/bin/env python3
"""A3 kanıtı: ISO içinde Wayland istemcisi masaüstünde pencere olarak açılıyor.

QEMU (virtio-gpu) açılır, serial konsolundan giriş yapılır,
arctian-wltest istemcisi başlatılır, QMP screendump alınır ve ekranda
istemci penceresinin gradyanı (beyaz bant) aranır.
Sonuç uydurulmaz; PNG + serial.log kanıt olarak kalır.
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
OUT = os.path.join(ROOT, "build/linux/test-wayland")
LOG = os.path.join(OUT, "serial.log")
SHOT_PPM = os.path.join(OUT, "screen.ppm")
SHOT_PNG = os.path.join(OUT, "screen.png")


def main():
    os.makedirs(OUT, exist_ok=True)
    if not os.path.isfile(ISO):
        print(f"ISO yok: {ISO}", file=sys.stderr)
        return 1
    for f in (LOG, SHOT_PPM, SHOT_PNG):
        if os.path.exists(f):
            os.remove(f)
    qmp_path = os.path.join(OUT, "qmp.sock")
    if os.path.exists(qmp_path):
        os.remove(qmp_path)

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

    print("[wl-test] QEMU başlıyor...")
    proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT)
    logf = open(LOG, "wb")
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

    ok = False
    try:
        if expect([r"login:"], 420, "login istemi") is None:
            return 1
        send("arctian")
        if expect([r"Password:"], 60, "parola") is None:
            return 1
        send("live")
        if expect([r"arctian@arctian:~\$ "], 90, "kabuk") is None:
            return 1

        # masaüstü servisi (KMS banneri) hazır mı?
        time.sleep(5)
        send("ls /run/arctian-wayland/ 2>&1")
        pump(6)
        sock = None
        for _ in range(60):
            try:
                sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                sock.connect(qmp_path)
                sock.settimeout(1.0)
                sock.recv(65536)
                break
            except Exception:
                if sock:
                    sock.close()
                sock = None
                time.sleep(0.2)
        if not sock:
            print("[kaldi] QMP bağlanamadı", file=sys.stderr)
            return 1
        sock.sendall(b'{"execute":"qmp_capabilities"}\n')
        time.sleep(0.5)

        # istemciyi başlat (masaüstü TTY1'de kalır, serial TTY ayrı)
        client = os.environ.get("WL_CLIENT", "arctian-wltest")
        if client == "firefox":
            send("mkdir -p /home/arctian/bos; "
                 "XDG_RUNTIME_DIR=/run/arctian-wayland WAYLAND_DISPLAY=wayland-0 "
                 "GDK_BACKEND=wayland MOZ_ENABLE_WAYLAND=1 HOME=/home/arctian "
                 "WAYLAND_DEBUG=1 firefox-esr --no-remote about:blank "
                 "> /tmp/wltest.log 2>&1 &")
            pump(75)
        else:
            send("XDG_RUNTIME_DIR=/run/arctian-wayland arctian-wltest > /tmp/wltest.log 2>&1 &")
            pump(20)
        send("cat /tmp/wltest.log 2>&1 | head -8; pgrep -c wltest || pgrep -c firefox")
        pump(6)
        print("---- istemci günlüğü ----")
        tail = buf.decode(errors="replace")[-800:]
        print(tail)

        sock.sendall(('{"execute":"screendump","arguments":'
                      '{"filename":"%s"}}\n' % SHOT_PPM).encode())
        time.sleep(3)
        ok = True
    finally:
        logf.close()
        try:
            proc.kill()
        except Exception:
            pass

    if not ok or not os.path.isfile(SHOT_PPM):
        print("[kaldi] ekran görüntüsü alınamadı", file=sys.stderr)
        return 1

    from PIL import Image
    im = Image.open(SHOT_PPM).convert("RGB")
    im.save(SHOT_PNG)
    w, h = im.size
    band = None
    for y in range(0, h, 2):
        whites = 0
        for x in range(0, w, 6):
            p = im.getpixel((x, y))
            if p[0] > 245 and p[1] > 245 and p[2] > 245:
                whites += 1
        if whites >= 25:
            band = y
            break
    if band is None:
        print("[kaldi] Wayland istemci penceresi görünmüyor", file=sys.stderr)
        return 1
    print(f"[GEÇTİ] Wayland istemcisi masaüstünde açıldı (bant y={band})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
