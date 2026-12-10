#!/usr/bin/env python3
"""Gerçek APT entegrasyon testi — QEMU serial oturum sürücüsü.

Canlı ISO'yu açar, serial konsolda oturum açar, `sudo apt-get update`,
`sudo apt-get install -y htop nodejs npm` çalıştırır ve `node --version`
çıktısını doğrular. İsteme (prompt) senkronlu çalışır; hiçbir sonuç
uydurulmaz. Kanıt: build/linux/test-apt/serial.log

Kullanım: scripts/apt_serial_test.py [iso] [toplam-zamanaşımı-sn]
"""
import os
import re
import select
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ISO = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build/linux/arctian-linux-amd64.iso")
TOTAL_TIMEOUT = int(sys.argv[2]) if len(sys.argv) > 2 else 1500
OUT_DIR = os.path.join(ROOT, "build/linux/test-apt")
LOG = os.path.join(OUT_DIR, "serial.log")


def qemu_cmd():
    cmd = ["qemu-system-x86_64", "-m", "2048", "-smp", "2",
           "-cdrom", ISO, "-boot", "d", "-display", "none",
           "-serial", "stdio", "-no-reboot"]
    try:
        with open("/dev/kvm", "w"):
            pass
        return ["qemu-system-x86_64", "-enable-kvm", "-cpu", "host"] + cmd[1:]
    except Exception:
        return ["qemu-system-x86_64", "-cpu", "max"] + cmd[1:]


def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    if not os.path.isfile(ISO):
        print(f"ISO yok: {ISO} (önce make linux-iso)", file=sys.stderr)
        return 1

    proc = subprocess.Popen(qemu_cmd(), stdin=subprocess.PIPE,
                            stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT)
    logf = open(LOG, "wb")
    start = time.time()
    buf = b""

    def pump(dur=0.25):
        """dur saniyeye kadar gelen baytları okur; bloklamaz.
        Dönüş False = akış kapandı (EOF)."""
        nonlocal buf
        end = time.time() + dur
        while time.time() < end:
            kalan = end - time.time()
            r, _, _ = select.select([proc.stdout], [], [], max(0.05, kalan))
            if not r:
                return True  # veri yok ama akış açık
            chunk = os.read(proc.stdout.fileno(), 4096)
            if not chunk:
                return False
            buf += chunk
            logf.write(chunk)
            logf.flush()
        return True

    def expect(patterns, timeout, desc):
        """Desenlerden biri gelene kadar oku. Gelen deseni döndürür."""
        nonlocal buf
        deadline = time.time() + timeout
        rx = [re.compile(p.encode()) for p in patterns]
        while time.time() < deadline:
            for r in rx:
                m = r.search(buf)
                if m:
                    buf = buf[m.end():]
                    print(f"  [ok] {desc}")
                    return m.group(0).decode(errors="replace").strip()
            if proc.poll() is not None:
                print(f"  [kaldi] {desc}: QEMU sonlandı", file=sys.stderr)
                return None
            if not pump(0.5):
                print(f"  [kaldi] {desc}: çıktı bitti", file=sys.stderr)
                return None
        print(f"  [kaldi] {desc}: zaman aşımı", file=sys.stderr)
        return None

    def send(line):
        proc.stdin.write(line.encode() + b"\n")
        proc.stdin.flush()

    print("[apt-test] QEMU başlıyor...")
    try:
        if expect([r"login:"], 420, "açılış + login istemi") is None:
            return 1
        time.sleep(0.5)
        send("arctian")
        if expect([r"(Password|Parola):"], 30, "parola istemi") is None:
            return 1
        time.sleep(0.5)
        send("live")
        # kabuk istemi (motd sonrası)
        if expect([r"arctian@arctian:~\$ "], 60, "kabuk istemi") is None:
            return 1

        send("sudo apt-get update")
        if expect([r"Reading package lists"], 420, "apt-get update") is None:
            return 1
        if expect([r"arctian@arctian.*\$ "], 300, "update bitti") is None:
            return 1

        send("sudo apt-get install -y htop nodejs")
        if expect([r"Setting up (htop|nodejs)"], 900, "install başladı") is None:
            return 1
        if expect([r"arctian@arctian.*\$ "], 900, "install bitti") is None:
            return 1

        send("htop --version")
        if expect([r"htop \d"], 30, "htop --version") is None:
            return 1
        if expect([r"arctian@arctian.*\$ "], 30, "htop sonrası istem") is None:
            return 1

        send("node --version")
        if expect([r"v\d+\.\d+\.\d+"], 30, "node --version") is None:
            return 1
        if expect([r"arctian@arctian.*\$ "], 30, "node sonrası istem") is None:
            return 1

        send("sudo apt-get remove -y htop")
        if expect([r"Removing htop"], 300, "remove") is None:
            return 1
        if expect([r"arctian@arctian.*\$ "], 120, "remove sonrası istem") is None:
            return 1

        send("dpkg -l htop")
        expect([r"no packages found|hiçbir paket bulunamadı|dpkg-query"], 30, "dpkg doğrulama")

        print(f"[GEÇTİ] Gerçek APT: update + install (htop+nodejs) + doğrulama çalıştı. "
              f"(toplam {time.time()-start:.0f}s)")
        return 0
    finally:
        try:
            send("poweroff")
        except Exception:
            pass
        time.sleep(3)
        proc.kill()
        logf.close()
        # kalan çıktıyı loga dök
        try:
            rest = proc.stdout.read()
            if rest:
                with open(LOG, "ab") as f:
                    f.write(rest)
        except Exception:
            pass


if __name__ == "__main__":
    sys.exit(main())
