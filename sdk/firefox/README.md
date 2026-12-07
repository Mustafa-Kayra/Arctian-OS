# Arctian OS — Self-Contained Single-File Firefox (`firefox.wlf`)

This directory contains the tooling and Ring-3 static-PIE self-extracting launcher for distributing and running official desktop **Firefox 161.0.1** (Turkish UI + GTK3 + Wayland + `arctian-wayland`) on Arctian OS as a single self-contained `.wlf` file.

## Single-File `.wlf` Layout

`firefox.wlf` is a standard `WLF1` (`WLF_FLAG_RING3_ELF`, RSA-2048 signed) container with an AppImage-style embedded runtime payload:

```
[WLF1 Header (228 B)]
[WLFM Meta Block]
[firefox.svg Icon (943 B)]
[Payload:
  [firefox_launcher.elf (static-PIE ELF64, ~63 KB)]
  [firefox_bundle.tar.gz (gzip -6 Alpine musl Firefox 161.0.1 + GTK3 + Wayland + tr.xpi + arctian-wayland)]
  [24-byte ARCFX1 Trailer: "ARCFX1\0\0" + uint64_t tar_offset + uint64_t tar_size]
]
[ASG1 + 256-byte RSA-2048 Signature (260 B at EOF)]
```

`posix_elf.c` streams only the ELF `PT_LOAD` segments of `firefox_launcher.elf`, ignoring the appended `.tar.gz` and trailer.

## Files in `sdk/firefox/`

- `fetch_alpine_firefox.sh` — Downloads Alpine Linux `edge` x86_64 `APKINDEX.tar.gz` (`main` + `community`), resolves the 150-package dependency closure, extracts APKs into `/home/duck/firefox-runtime/rootfs/`, installs Mozilla Turkish `tr.xpi` (`langpack-tr@firefox.mozilla.org.xpi`) and `defaults/pref/arctian.js`, compiles GLib GSettings schemas (`gschemas.compiled`), configures `/etc/ld-musl-x86_64.path` and `/etc/fonts/local.conf`, stages `build/userland/arctian-wayland.elf` at `usr/bin/arctian-wayland`, trims with `TRIM_MESA_LLVM=1` (pure `wl_shm` Software WebRender SWGL), verifies recursive `readelf -d` closure (`0` missing `.so` libraries), and compresses into `/home/duck/firefox-runtime/firefox_bundle.tar.gz`.
- `firefox_launcher.c` — Ring-3 static-PIE self-extracting launcher (`PT_INTERP=0`, `NEEDED=0`, `TEXTREL=0`) compiled to `build/userland/firefox_launcher.elf`:
  - Checks `/opt/firefox/.ready_161`; if missing, locates the `"ARCFX1\0\0"` trailer in its own `.wlf`, opens an `arctian_ui.h` dark progress window, streams the embedded `.tar.gz` to `/tmp/firefox_bundle.tar.gz`, extracts via `/apps/busybox.wlf tar -xzf /tmp/firefox_bundle.tar.gz -C /opt/firefox`, ensures `/lib/ld-musl-x86_64.so.1` exists, removes `/tmp/firefox_bundle.tar.gz`, and writes `/opt/firefox/.ready_161`.
  - Starts `/opt/firefox/usr/bin/arctian-wayland` in background if `/run/user/1000/wayland-0` is not active.
  - Sets `WAYLAND_DISPLAY=wayland-0`, `XDG_RUNTIME_DIR=/run/user/1000`, `GDK_BACKEND=wayland`, `MOZ_ENABLE_WAYLAND=1`, `GTK_A11Y=none`, `MOZ_DISABLE_CONTENT_SANDBOX=1`, `MOZ_DISABLE_GMP_SANDBOX=1`, `MOZ_DISABLE_RDD_SANDBOX=1`, `HOME=/belgeler`, `LD_LIBRARY_PATH=/opt/firefox/usr/lib/firefox:/opt/firefox/usr/lib:/opt/firefox/lib`, `FONTCONFIG_PATH=/opt/firefox/etc/fonts`, `XDG_DATA_DIRS=/opt/firefox/usr/share`, and `execve("/opt/firefox/usr/lib/firefox/firefox", ...)`.
- `build_firefox.sh` — Builds `build/userland/firefox_launcher.elf`, `hello_dyn.elf`, packs the self-contained `firefox.wlf` into `/home/duck/firefox-runtime/firefox.wlf` and `build/wlf/firefox.wlf`, and validates WLF1, CRC, RSA-2048 signature, inner ELF64, and `ARCFX1\0\0` trailer.
- `hello_dyn.c` — Minimal dynamic `musl` ELF64 smoke test (`hello_dyn.elf`).
- `firefox.svg` — Application icon for `firefox.wlf`.
