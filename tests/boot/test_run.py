"""Offline acceptance checks only. The real matrix always launches QEMU."""

from pathlib import Path
import tempfile
import unittest
from unittest.mock import Mock, patch

from PIL import Image

import run

BIOS = b"12SLK[mk] start\n"
UEFI = b"ARCTIAN-UEFI-JUMP: ebs=OK entry=0x100000\r\n[mk] start\n"
PICKER = b"[inst] fb active=1 w=1024 h=768\n[inst] disks=0\n[inst] picker ready\n"
JUMP = b"[kp] jumping to desktop\n"
FRAME = b"[INF] boot: desktop first frame\n"


class BootLogTest(unittest.TestCase):
    def test_order_and_firmware(self):
        self.assertIsNone(run.missing(BIOS + PICKER, "normal", False))
        self.assertIsNone(run.missing(UEFI + JUMP + FRAME, "debug", True))
        self.assertIsNotNone(run.missing(UEFI + PICKER, "normal", False))
        self.assertIsNotNone(run.missing(BIOS + PICKER, "normal", True))
        self.assertIsNotNone(run.missing(BIOS + FRAME + JUMP, "debug", False))

    def test_picker_requires_active_framebuffer_and_zero_target_disks(self):
        for marker in (b"fb active=1", b"disks=0", b"picker ready"):
            data = BIOS + PICKER.replace(marker, b"")
            self.assertIsNotNone(run.missing(data, "normal", False))
        self.assertIsNotNone(run.missing(BIOS + JUMP + FRAME, "normal", False))
        self.assertIsNotNone(run.missing(BIOS + PICKER, "debug", False))

    def test_blank_frame_is_retained_but_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            ppm = Path(tmp) / "frame.ppm"
            png = ppm.with_suffix(".png")
            Image.new("RGB", (32, 32)).save(ppm)
            with self.assertRaisesRegex(ValueError, "tek renkli"):
                run.save_frame(ppm, png)
            self.assertTrue(png.is_file())

    def observe(self, first, last, exit_code=None, mode="debug"):
        proc, log = Mock(), Mock()
        proc.poll.return_value = proc.returncode = exit_code
        log.read_bytes.side_effect = [first, last]
        with patch.object(run, "time") as clock:
            clock.monotonic.side_effect = [0, 1, 1 + max(run.GRACE, run.TIMEOUT)]
            return run.observe(proc, log, mode, False)

    def test_late_fault_overrides_success(self):
        ok = BIOS + JUMP + FRAME
        self.assertIsNone(self.observe(ok, ok))
        for fault in (b"[FTL] panic: Debug", b"ARCTIAN-UEFI-PANIC", b"FATAL", b"[isr] EXC"):
            with self.subTest(fault=fault):
                self.assertIn("kritik hata", self.observe(ok, ok + fault))

    def test_late_installer_panic_is_not_success(self):
        ok = BIOS + PICKER
        self.assertIn("kritik hata", self.observe(ok, ok + b"PANIC", mode="normal"))

    def test_handoff_alone_times_out(self):
        self.assertIn("desktop first frame", self.observe(BIOS + JUMP, BIOS + JUMP))

    def test_early_clean_exit_fails(self):
        ok = BIOS + JUMP + FRAME
        self.assertIn("erken", self.observe(ok, ok, exit_code=0))


if __name__ == "__main__":
    unittest.main()
