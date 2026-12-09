#!/usr/bin/env python3
"""Grafik açılış testi: canlı ISO, Arctian masaüstünü DRM (KMSDRM) üzerinde
açmalı. QEMU virtio-gpu + QMP screendump ile kanıt alınır.

Kanıt ölçütü: ekran görüntüsü metin konsolu değil, renkli masaüstü
(wallpaper) olmalı — piksel renk çeşitliliği ile ölçülür. Sonuç uydurulmaz;
PNG + serial.log kanıt olarak build/linux/test-gui/ altında kalır.

Kullanım: scripts/test-gui.py [iso] [bekleme-sn]
"""
import os
import socket
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ISO = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build/linux/arctian-linux-amd64.iso")
WAIT = int(sys.argv[2]) if len(sys.argv) > 2 else 200
OUT = os.path.join(ROOT, "build/linux/test-gui")
LOG = os.path.join(OUT, "serial.log")
SHOT_PPM = os.path.join(OUT, "screen.ppm")
SHOT_PNG = os.path.join(OUT, "screen.png")


def qmp_cmd(sock, cmd):
    sock.sendall((cmd + "\n").encode())
    time.sleep(0.6)
    data = b""
    sock.settimeout(0.5)
    try:
        while True:
            part = sock.recv(65536)
            if not part:
                break
            data += part
    except socket.timeout:
        pass
    return data.decode(errors="replace")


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
           "-vga", "none",
           "-device", "virtio-gpu-pci",
           "-device", "virtio-keyboard-pci", "-device", "virtio-tablet-pci",
           "-cdrom", ISO, "-boot", "d", "-display", "none",
           "-serial", f"file:{LOG}",
           "-qmp", f"unix:{qmp_path},server,nowait",
           "-no-reboot"]
    try:
        with open("/dev/kvm", "w"):
            pass
        cmd[1:1] = ["-enable-kvm", "-cpu", "host"]
    except Exception:
        cmd[1:1] = ["-cpu", "max"]

    print(f"[gui-test] QEMU (virtio-gpu) başlıyor, {WAIT}s bekleyecek...")
    proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)
    try:
        # QMP bağlan
        sock = None
        for _ in range(50):
            try:
                sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                sock.connect(qmp_path)
                sock.settimeout(1.0)
                sock.recv(65536)  # bant başlangıcı
                break
            except Exception:
                if sock:
                    sock.close()
                    sock = None
                time.sleep(0.2)
        if not sock:
            print("[kaldi] QMP bağlanamadı", file=sys.stderr)
            return 1
        qmp_cmd(sock, '{"execute":"qmp_capabilities"}')

        time.sleep(WAIT)
        qmp_cmd(sock, '{"execute":"screendump","arguments":{"filename":"%s"}}' % SHOT_PPM)
        time.sleep(2)

        # ayrıca serial logda servis durumuna bak
        service_seen = False
        if os.path.isfile(LOG):
            with open(LOG, "r", errors="replace") as f:
                data = f.read()
            # Uygulamanın /dev/kmsg banneri seri konsola düşer (systemd
            # durum satırları ise yalnız VGA konsoluna gider).
            service_seen = "arctian-desktop: KMS aktif" in data
    finally:
        try:
            sock.close()
        except Exception:
            pass
        proc.kill()

    if not os.path.isfile(SHOT_PPM) or os.path.getsize(SHOT_PPM) < 10000:
        print("[kaldi] ekran görüntüsü alınamadı", file=sys.stderr)
        return 1

    # Kanıt: PNG'ye çevir ve renk çeşitliliğini ölç
    try:
        from PIL import Image
        im = Image.open(SHOT_PPM).convert("RGB")
        im.save(SHOT_PNG)
        small = im.resize((160, 100))
        colors = len(set(small.getdata()))
        print(f"[gui-test] benzersiz renk (160x100 örnekte): {colors}")
    except Exception as e:
        print(f"[kaldi] görüntü işlenemedi: {e}", file=sys.stderr)
        return 1

    # Metin konsolu tipik olarak <40 renk; Liquid Glass masaüstü yüzlerce.
    # GRUB menüsü de renk sayısını geçebildiği için servis kanıtı şart.
    if colors >= 60 and service_seen:
        print(f"[GEÇTİ] Grafik masaüstü açıldı ({colors} renk; servis göründü: {service_seen})")
        return 0
    print(f"[KALDI] Grafik masaüstü kanıtı yok ({colors} renk; servis: {service_seen}).",
          file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
