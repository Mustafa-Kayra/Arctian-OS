"""Boot both independent Arctian ISOs, not the Debian desktop port."""

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

from PIL import Image

QEMU = os.environ.get("QEMU", "qemu-system-x86_64")
# COM1 emitted by stage1_iso.asm + stage2.asm, or by boot/uefi/elf_jump.c.
BIOS_JUMP = b"12SLK"
UEFI_JUMP = b"ARCTIAN-UEFI-JUMP: ebs=OK"
MARKERS = {
    "normal": (b"[inst] fb active=1 ", b"[inst] disks=0", b"[inst] picker ready"),
    "debug": (b"[kp] jumping to desktop", b"[INF] boot: desktop first frame"),
}
FATAL = re.compile(rb"panic|fatal|\[FTL\]|\[isr\]\s+EXC\b|triple fault", re.I)
TIMEOUT, GRACE = 60, 5  # seconds before and after the last required marker


def firmware():
    """Prefer matched CODE/VARS pairs. Never let QEMU write to the template."""
    code, variables = os.getenv("OVMF_CODE"), os.getenv("OVMF_VARS")
    if code or variables:
        if not (code and variables and Path(code).is_file() and Path(variables).is_file()):
            raise ValueError("OVMF_CODE ve OVMF_VARS birlikte, mevcut dosyalar olmalı")
        return Path(code), Path(variables)
    for directory in ("/usr/share/OVMF", "/usr/share/ovmf", "/usr/share/edk2/ovmf"):
        for suffix in ("_4M", ""):
            code = Path(directory) / f"OVMF_CODE{suffix}.fd"
            variables = Path(directory) / f"OVMF_VARS{suffix}.fd"
            if code.is_file() and variables.is_file():
                return code, variables
    combined = Path("/usr/share/ovmf/OVMF.fd")
    if combined.is_file():
        return combined, None
    raise ValueError("OVMF bulunamadı: ovmf kurun veya OVMF_CODE ve OVMF_VARS verin")


def missing(data, mode, uefi):
    """Return the first missing milestone in boot order, not just the last log line."""
    expected = (UEFI_JUMP if uefi else BIOS_JUMP, b"[mk] start")
    offset = 0
    for marker in expected + MARKERS[mode]:
        found = data.find(marker, offset)
        if found < 0:
            return marker
        offset = found + len(marker)
    return None


def observe(proc, log, mode, uefi):
    deadline = time.monotonic() + TIMEOUT
    ready = None
    while True:
        data = log.read_bytes()
        now = time.monotonic()
        if FATAL.search(data):
            return "seri günlükte kritik hata"
        if proc.poll() is not None:
            return f"QEMU erken kapandı (çıkış {proc.returncode})"
        if ready is None:
            marker = missing(data, mode, uefi)
            if marker is None:
                ready = now
            elif now >= deadline:
                return f"zaman aşımı ({TIMEOUT} sn), eksik: {marker.decode()}"
        elif now - ready >= GRACE:
            return None
        time.sleep(0.1)


def save_frame(ppm, png):
    # Record even a blank framebuffer so a failed run is diagnosable.
    with Image.open(ppm) as frame:
        frame.save(png)
        if frame.getcolors(1) is not None:
            raise ValueError("tek renkli ekran")


def screenshot_and_quit(proc, ppm, png):
    """Use QMP over private pipes; no TCP server or interactive guest input."""
    commands = [
        {"execute": "qmp_capabilities"},
        {"execute": "screendump", "arguments": {"filename": str(ppm)}},
        {"execute": "query-status"},
        {"execute": "quit"},
    ]
    data = b"".join(json.dumps(cmd).encode() + b"\n" for cmd in commands)
    output, _ = proc.communicate(data, timeout=5)
    replies = []
    for line in output.splitlines():
        message = json.loads(line)
        if "error" in message:
            raise ValueError(str(message["error"]))
        if "return" in message:  # Ignore the greeting and asynchronous events.
            replies.append(message["return"])
    if proc.returncode or len(replies) != len(commands) or not replies[2].get("running"):
        raise ValueError("QEMU erken kapandı veya çalışmıyor")
    save_frame(ppm, png)


def boot(iso, log, mode, uefi, ovmf):
    cmd = [QEMU, "-no-user-config", "-machine", "q35" if uefi else "pc",
           "-accel", "tcg", "-cpu", "max", "-smp", "4", "-m", "1024M",
           "-net", "none", "-display", "none", "-monitor", "none",
           "-serial", f"file:{log}", "-qmp", "stdio", "-no-reboot", "-boot", "order=d",
           "-drive", f"file={iso},media=cdrom,index=2,format=raw,readonly=on"]
    if os.getenv("QEMU_ROM_DIR"):
        cmd += ["-L", os.environ["QEMU_ROM_DIR"]]
    log.write_bytes(b"")  # A previous run must not satisfy the first poll.
    png = log.with_suffix(".png")
    png.unlink(missing_ok=True)
    with tempfile.TemporaryDirectory(prefix="arctian-boot-") as tmp:
        if uefi:
            code, template = ovmf
            if template is None:
                cmd += ["-bios", str(code)]
            else:
                variables = Path(tmp) / "vars.fd"
                shutil.copyfile(template, variables)
                cmd += ["-drive", f"if=pflash,format=raw,readonly=on,file={code}",
                        "-drive", f"if=pflash,format=raw,file={variables}"]
        with tempfile.TemporaryFile() as err, subprocess.Popen(
            cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=err
        ) as proc:
            try:
                error = observe(proc, log, mode, uefi)
                if proc.poll() is None:
                    try:
                        screenshot_and_quit(proc, Path(tmp) / "frame.ppm", png)
                    except (OSError, ValueError, subprocess.TimeoutExpired) as exc:
                        error = error or f"ekran doğrulanamadı: {exc}"
                else:
                    error = f"QEMU erken kapandı (çıkış {proc.returncode})"
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait()
                err.seek(0)
                with log.open("ab") as output:
                    shutil.copyfileobj(err, output)
    # Include any bytes received between the last poll and QEMU shutdown.
    if FATAL.search(log.read_bytes()):
        return "seri günlükte kritik hata"
    return error


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    args = parser.add_mutually_exclusive_group(required=True)
    args.add_argument("--check", action="store_true")
    args.add_argument("--out", type=Path)
    options = parser.parse_args()
    if not shutil.which(QEMU):
        raise ValueError(f"QEMU bulunamadı: {QEMU}")
    ovmf = firmware()
    if options.check:
        return 0

    failures = total = 0
    for mode in MARKERS:
        iso = options.out / mode / "arctian.iso"
        if not iso.is_file():
            raise ValueError(f"ISO bulunamadı: {iso}")
        for uefi in (False, True):
            total += 1
            name = f"{mode}-{'uefi' if uefi else 'bios'}"
            log = options.out / f"{name}.log"
            print(f"[boot] {name} → {log}", flush=True)
            error = boot(iso, log, mode, uefi, ovmf)
            if error:
                failures += 1
                print(f"FAIL {name}: {error}", file=sys.stderr)
                print("\n".join(log.read_text(errors="replace").splitlines()[-12:]), file=sys.stderr)
            else:
                print(f"PASS {name}: {MARKERS[mode][-1].decode()} + {GRACE} sn", flush=True)
    print(f"[boot] {total - failures}/{total}")
    return int(failures != 0)


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError) as exc:
        sys.exit(f"[boot] FAIL: {exc}")
