#!/usr/bin/env python3
"""A5 kanıtı: Süper+F kısayolu Firefox'u Wayland istemcisi olarak başlatıyor mu?

QEMU açılır, giriş yapılır, QMP send-key ile Süper+F gönderilir ve
serial üzerinden firefox-esr sürecinin varlığı sorulur. Sonuç
uydurulmaz; serial.log kanıt olarak kalır.
"""
import json
import os
import re
import select
import socket
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ISO = os.path.join(ROOT, "build/linux/arctian-linux-amd64.iso")
OUT = os.path.join(ROOT, "build/linux/test-launcher")
LOG = os.path.join(OUT, "serial.log")


def main():
    os.makedirs(OUT, exist_ok=True)
    if not os.path.isfile(ISO):
        print(f"ISO yok: {ISO}", file=sys.stderr)
        return 1
    if os.path.exists(LOG):
        os.remove(LOG)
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

    print("[launcher] QEMU başlıyor...")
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
        rx = [re.compile(p.encode(), re.M) for p in patterns]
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

    def qmp(js):
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.settimeout(3.0)
        s.connect(qmp_path)
        s.recv(65536)
        s.sendall(b'{"execute":"qmp_capabilities"}\n')
        time.sleep(0.3)
        s.sendall(js.encode() + b"\n")
        time.sleep(0.6)
        try:
            out = s.recv(65536).decode(errors="replace")
        except Exception:
            out = ""
        s.close()
        return out

    try:
        if expect([r"login:"], 420, "login istemi") is None:
            return 1
        send("arctian")
        if expect([r"(Password|Parola):"], 60, "parola") is None:
            return 1
        send("live")
        if expect([r"arctian@arctian:~\$ "], 90, "kabuk") is None:
            return 1
        time.sleep(6)

        print("[launcher] Süper+F gönderiliyor...")
        resp = qmp(json.dumps({"execute": "send-key", "arguments": {
            "keys": [{"type": "qcode", "data": "meta_l"},
                     {"type": "qcode", "data": "f"}]}}))
        print(f"  [qmp] {resp.strip()[:200]}")
        time.sleep(12)

        send("cat /tmp/wlshell-keys.log 2>/dev/null | tail -8; printf 'IZI-SON-%s\\n' \"$(date +%s)\"")
        if expect([r"^IZI-SON-1[0-9]{9}$"], 20, "tuş izi") is None:
            print("[uyari] tuş izi alınamadı", file=sys.stderr)
        send("tail -6 /tmp/firefox-launch.log 2>/dev/null; printf 'BASLATMA-SON-%s\\n' \"$(date +%s)\"")
        if expect([r"^BASLATMA-SON-1[0-9]{9}$"], 20, "başlatma günlüğü") is None:
            print("[uyari] başlatma günlüğü alınamadı", file=sys.stderr)
        send("printf 'SAYIM-BAS-%s\\n' \"$(date +%s)\"")
        if expect([r"^SAYIM-BAS-1[0-9]{9}$"], 20, "sayım başı") is None:
            return 1
        send("pgrep -c firefox-esr || echo 0")
        send("printf 'SAYIM-SON-%s\\n' \"$(date +%s)\"")
        if expect([r"^SAYIM-SON-1[0-9]{9}$"], 30, "süreç sayımı") is None:
            return 1
        text = open(LOG, "rb").read().decode(errors="replace")
        text = re.sub(r"\x1b\[[0-9;?]*[a-zA-Z]", "", text)
        seg = re.search(r"SAYIM-BAS-1[0-9]{9}\r?\n(.*?)SAYIM-SON-1[0-9]{9}", text, re.S)
        nums = re.findall(r"^\s*(\d+)\s*$", seg.group(1), re.M) if seg else []
        n = int(nums[-1]) if nums else 0
        print(f"[launcher] firefox-esr süreç sayısı: {n}")
        if n > 0:
            print("[GEÇTİ] Süper+F Firefox'u başlattı")
            return 0
        print("[KALDI] Süper+F Firefox'u başlatmadı", file=sys.stderr)
        return 1
    finally:
        logf.close()
        try:
            proc.kill()
        except Exception:
            pass


if __name__ == "__main__":
    sys.exit(main())
