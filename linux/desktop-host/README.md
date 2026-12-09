# Arctian Masaüstü — Linux Host Portu (A2)

Özel çekirdekte ring-0'da çalışan LVGL Liquid Glass masaüstünün Linux kullanıcı
alanı çalıştırıcısı. `desktop/` UI kodu **değiştirilmeden** derlenir; yalnızca
port katmanı burada yaşar.

## Mimari

```
desktop/*.c (LVGL kabuk + uygulamalar, değişmeden)
        │  asi_t (Arctian System Interface v2)
        ▼
linux/desktop-host/asi_linux.c   ← çekirdeğin yerine geçen Linux gerçeklemesi
  fs     → host dosya sistemi ($ARCTIAN_HOME, öntanımlı ~/.arctian-host)
  posix  → gerçek ELF64 çalıştırma (fork/exec)
  net    → BSD soketleri (DNS, TCP)
  time   → CLOCK_MONOTONIC + tz ofseti
  wlf    → şimdilik reddeder (A4 uyumluluk katmanı gelecek)
        ▼
linux/desktop-host/main.c        ← SDL2 arka ucu (pencere + headless kanıt modu)
```

## Derleme ve çalıştırma

```sh
sudo apt install libsdl2-dev
make -C linux/desktop-host           # build/host/arctian-desktop
make -C linux/desktop-host run       # pencerede çalıştır
```

## Kanıt (headless test)

```sh
make -C linux/desktop-host shot
# build/host/shots/desktop.bmp — duvar kâğıdı + ikonlar + dock + saat
```

Sentetik etkileşim: `--click X,Y` (kare bazlı tık enjeksiyonu),
`--shot out.bmp --shot-after N` (kare N'de BMP kanıtı),
`--headless` (SDL dummy sürücüsü), `--home DIR` (dosya kökü).

ARCTIAN_DEBUG_BOOT=1 (Makefile'da varsayılan) kilit ekranını atlar; gerçek
kilit ekranı etkileşimi A5 testlerinde doğrulanır.

## Bilinen sınırlar (A2 ilk dilim)

- Grafik arka ucu SDL2; DRM/KMS + libinput hedefi sonraki dilim
- Ses (PipeWire köprüsü) kapalı — asi_audio present=0
- Wayland compositor entegrasyonu (Firefox köprüsü) A3'te
- .wlf paketleri çalışmaz (A4)
