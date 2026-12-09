# Migrasyon Yol Haritası

Öncelik sırası (sabit): **Çalışan Linux altyapısı → Grafik masaüstü → Donanım desteği →
Uygulamalar → Kurulum ISO'su → Optimizasyon.**

Her aşamanın çıkışı çalışan, QEMU'da kanıtlanmış bir sistemdir. Kısmi çıktılar "çalışıyormuş"
gibi gösterilmez; tamamlanmayan aşama bir sonrakinin ön koşulu olur.

## A0 — Analiz ve plan (bu dal, ilk PR)

- [x] Depo analizi → [ANALIZ.md](ANALIZ.md)
- [x] Aşama planı (bu belge)
- [ ] Legacy/aktif ayrımı belgelendi (hiçbir kod silinmedi)

## A1 — Çalışan Linux altyapısı: Debian live ISO (Aşama 1, bu dal)

Tek komutla tekrarlanabilir build: `scripts/build-iso.sh`

- [x] live-build tabanlı Debian Stable (trixie) amd64 konfigürasyonu (`debian/`)
- [x] Linux kernel + initramfs ile BIOS ve UEFI açılış (GRUB2, GPT/iso-hybrid)
- [x] Arctian markası: hostname, motd, os-release, GRUB teması (logo)
- [x] ext4 varsayılan FS hedefi, network-manager kurulu, APT depoları etkin
- [x] ISO bütünlük kontrolü + `scripts/test-qemu.sh` ile BIOS/UEFI açılış testi
- Çıktı: `build/linux/arctian-linux-amd64.iso` — canlı konsol sistemi (GUI henüz yok, A2'de)

## A2 — Grafik masaüstü: LVGL kabuğu Linux'ta çalışsın

- [x] `linux/desktop-host/`: `desktop/` kodunu Linux kullanıcı alanında derleyen build
      (mevcut `lv_port.c` sözleşmesi üzerinden; hiçbir UI kodu değiştirilmedi)
- [x] Backend 1: SDL2 — geliştirme ve headless QEMU/CI testi için
- [ ] Backend 2: DRM/KMS + libinput + evdev (gerçek ve QEMU VirtIO-GPU)
- [x] `asi_t` Linux implementasyonu (fs → POSIX, net → socket, proc → /proc, …)
- [ ] Kabuk systemd servisi olarak otomatik başlar (getty değil, doğrudan DRM üstünde)
- [x] Kanıt: headless ekran görüntüsü — Liquid Glass masaüstü + dock'a gerçek
      tıkla açılan Ayarlar penceresi (`linux/desktop-host/README.md`)

## A3 — Wayland compositor entegrasyonu

- [ ] `arctian_wayland.c` tabanlı compositor: LVGL kabuk kendi yüzeyini çizer,
      Wayland istemci yüzeyleri `windows.c` çerçevelerine kompozit edilir
- [ ] Firefox `MOZ_ENABLE_WAYLAND=1` ile çalışır
- Kanıt: masaüstünde çalışan Firefox penceresi

## A4 — `.wlf` uyumluluk katmanı

- [ ] `.wlf` yükleyici (kullanıcı alanı) + `wolf_api_t` köprüsü (broker soket/SHM)
- [ ] Eski paketlerin (Şafak, Mürekkep, Abaküs, Sahne, Mercek) çalışması; çalışmayanlar için
      ELF64 yeniden derleme yolu
- Kanıt: paket bazlı test listesi

## A5 — Uygulama doğrulama

- [ ] Her gömülü uygulama için işlev testi (açılır, kullanılır, kapanır)
- [ ] Arctian Store: APT arka uçlu GUI paket yönetimi
- [ ] Türkçe girdi (TR-Q/TR-F) ve Türkçe karakter doğrulaması

## A6 — Kurulumcu ve kalıcı sistem

- [ ] Disk kurulumu: GPT + ext4 + GRUB2, BIOS ve UEFI
- [ ] Windows ile dual-boot (os-prober)
- [ ] Kurulum UI'si (LVGL, mevcut `install/` iş akışının karşılığı)
- Kanıt: QEMU'da ISO → diske kurulum → yeniden başlatıp kurulu sistemden açılış

## A7 — Marka derinleştirme

- [ ] Plymouth boot splash (Arctian logo + animasyon)
- [ ] Giriş/kilit ekranı entegrasyonu (`lock.c` → oturum yönetimi)
- [ ] Arctian sistem sesleri, ikon seti, duvar kâğıtları tam paket

## A8 — Donanım desteği ve optimizasyon

- [ ] QEMU/KVM + VirtualBox testleri, NVIDIA/Intel/AMD sürücü paketleri
- [ ] Boyut/başlatma süresi optimizasyonu, squashfs sıkıştırma ayarı
- [ ] Release: imzalı ISO, sürüm notları

## Sürüm politikası

Debian Stable tabanı: `trixie` (güncel stable). Sürüm numarası `version.json` ile uyumlu
şekilde devam eder (Linux migrasyonu ilk sürümü: **1.5-linux**).
