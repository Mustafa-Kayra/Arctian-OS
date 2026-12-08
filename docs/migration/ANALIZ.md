# Arctian OS → Linux/Debian Migrasyon: Mimari Analiz

Durum: **Aşama 0** — mevcut kod tabanının analizi (v1.4.1, `9786e43`).
Bu belge, özel çekirdeğin görevlerini Linux/Debian altyapısına taşırken **neyin korunacağını,
neyin değişeceğini ve neden** kayıt altına alır. Uygulama planı: [YOL-HARITASI.md](YOL-HARITASI.md).

## 1. Mevcut mimarinin özeti

Arctian OS 1.4.1, tek depoda sıfırdan yazılmış bir masaüstü işletim sistemidir:

| Katman | Konum | Bugün ne yapıyor |
|---|---|---|
| Önyükleyici | `boot/` | Kendi stage1/stage2 (MBR + El Torito + UEFI PE-COFF), Live-USB RAMDisk |
| Çekirdek modülleri | `main_kernel/` | GDT/IDT, sayfalama, SMP zamanlayıcı, ring-3 geçişi, AMOD modül yükleyici |
| Genişletilmiş çekirdek | `kernel_plus/` | Sürücüler (VirtIO, Intel, NVIDIA, BGA), IPv4/IPv6+TCP+TLS 1.3 ağ yığını, ses (HDA/VirtIO/AC'97), girdi, USB xHCI, AFS, **Ring-3 POSIX/ELF64 alt sistemi** (`kernel_plus/posix/`) |
| Dosya sistemi | `lib/afs.c` | AFS v7 (65.536 dosya, çoklu-extent, uid/gid/mode), FAT32 RW, exFAT RO, ISO9660, blok katmanı (AHCI/NVMe) |
| Masaüstü kabuğu | `desktop/` | **LVGL tabanlı Liquid Glass kabuk, ring-0 kernel modülü** (`desktop.bin` @ 0x1000000): taskbar, dock, 4 sütunlu Başlat, Hızlı Ayarlar, Bildirimler, Ağ paneli, Kilit ekranı, pencereler (`windows.c`), OOBE, duvar kâğıdı, tema motoru (`theme/adl_wolf.c`) |
| Gömülü uygulamalar | `desktop/apps/` | `terminal`, `filemanager`, `settings`, `hesap`, `saat`, `metin`, `foto`, `medya`, `takvim`, `taskmgr`, `duckstore`, `browser`, `asistan`, `systools`, `trash`, `wolf_engine` — hepsi `app_entry(lv_obj_t *win, asi_t *asi)` imzalı LVGL uygulaması |
| Uygulama ABI | `include/arctian/asi.h`, `wlf.h` | `asi_t` köprüsü (21 alt sistem: console, fs, net, proc, audio, …) ve `.wlf` paket biçimi (ring-3, `wolf_api_t` + 94 trampoline, `SYS_WOLF_CALL`) |
| Wayland köprüsü | `sdk/wayland/arctian_wayland.c` | Ring-3, **elle yazılmış Wayland tel protokol sunucusu** — standart Wayland istemcilerini (Firefox dahil) Arctian `posix_gfx` çağrılarına (syscall 500..508) bağlar |
| Kurulumcu | `install/` | AFS disk görüntüsüne kurulum yapan kendi kurulum arayüzü |
| SDK | `sdk/` | `arctian-cc` (musl statik-PIE araç zinciri), `.wlf` derleyicisi, vendored WebKit/Firefox, busybox/python/lua kullanıcısı |
| Üçüncü parti | `third_party/` | LVGL, mbedTLS |

## 2. Neden doğrudan taşıma değil, çeviri?

Mevcut kodun Linux'a taşınmasındaki kritik farklar:

1. **Kabuk ring-0'da çalışıyor.** `desktop/` kodu freestanding (libc yok) ve çekirdek
   adres uzayında derleniyor. Linux'ta bu kod bir **kullanıcı alanı süreci** olmalı.
   İyi haber: LVGL zaten bir port katmanıyla çalışıyor (`desktop/port/lv_port.c`):
   çizim çıkışı bir backbuffer'a, girdi `asi_t` üzerinden geliyor. Yani ring-0 bağımlılığı
   port katmanında toplanmış durumda; UI kodunun kendisi (`taskbar.c`, `startmenu.c`,
   `quickctl.c`, …) port edilebilir, yeniden yazılmaz.
2. **AFS v7 → ext4.** AFS kodu korunur (legacy, salt-okunur araç olarak), sistem ext4'e geçer.
3. **Ağ/ses/sürücü yığınları → kernel + kullanıcı alanı daemons.** `kernel_plus/` içindeki
   rtl8169/e1000/hda/xhci/… kodları Linux çekirdeğinin karşılıklarıyla değişir; taşınmaz.
   Bunların kullanıcı yüzü (NetworkManager, PipeWire, udev) Debian paketleridir.
4. **Ring-3 POSIX alt sistemi zaten Linux SysV ABI uyumlu.** `kernel_plus/posix/`, modern
   ELF64 ikililerini (Firefox dahil) Arctian syscall tablosuyla çalıştırıyordu. Linux'ta
   bu katmanın işini **Linux çekirdeği + glibc** yapar: `sdk/toolchain/` ile derlenen
   ikililer standart Linux ELF64 olur. `.wlf` biçimi için uyumluluk katmanı ayrı aşamadır.
5. **Wayland köprüsü tersine çevrilecek.** Bugün `arctian_wayland.c` Wayland istemcilerini
   Arctian grafik çağrılarına çeviriyor. Hedef mimaride Arctian kabuğu **Wayland compositor**
   olacak: kabuk LVGL ile kendi yüzeyini çizer, standart Wayland istemcilerinin yüzeylerini
   pencerelerin içine kompozit eder. Mevcut tel protokol kodu bu compositor'ın temelidir.

## 3. Görev aktarım tablosu (özel çekirdek → Linux/Debian)

| Arctian bileşeni | Linux/Debian karşılığı | Korunacak mı? |
|---|---|---|
| `boot/` stage1/stage2 | GRUB2 (+ shim/SB altyapısı ileride) | Marka: GRUB teması + Arctian splash |
| AMOD modül yükleyici | Linux çekirdeği + initramfs + systemd | Hayır |
| `main_kernel/` (GDT/IDT/paging/sched) | Linux çekirdeği | Hayır |
| `kernel_plus/` sürücüler | Linux sürücüleri + udev | Hayır |
| `kernel_plus/net` (IPv4/6, TCP, TLS) | Linux network stack, NetworkManager, OpenSSL/GnuTLS | Hayır |
| `kernel_plus/audio` | PipeWire + ALSA | Hayır |
| AFS v7 | ext4 (varsayılan), AFS kodu legacy araç olarak durur | Okuma aracı ileride |
| `desktop/` LVGL kabuk | **Aynı kod**, Linux kullanıcı alanında; DRM/KMS + libinput backend; Wayland compositor'a evrilir | **EVET — çekirdek hedef** |
| `desktop/apps/*` | Aynı LVGL uygulamaları, aynı `asi_t` arayüzü | **EVET** |
| `asi_t` alt sistemleri | Linux API'lerine eşlenen implementasyon | Arayüz korunur |
| `.wlf` paket | Uyumluluk katmanı (loader + `wolf_api_t` köprüsü) | Biçim korunur |
| `sdk/toolchain/` | Standart gcc/clang ELF64 hedefi | Evet (hedef değişir) |
| `install/` kurulumcu | Yeni kurulumcu (kalıcı disk kurulumu, GRUB2, dual-boot) | İşlev korunur, kod yeniden hedeflenir |
| `design/` (logo, wallpaper, font, renkler) | Aynen korunur; GRUB, Plymouth, kabuk, ikonlar buradan beslenir | **EVET** |
| `store/` + DuckStore | APT + Arctian Store GUI (apt arka ucu) | Evet |
| Türkçe UTF-8 | locale `tr_TR.UTF-8` + mevcut klavye haritaları | Evet |

## 4. Korunacak özellik envanteri (taahhüt listesi)

Masaüstü (kaynak: `desktop/`, tamamı LVGL + mevcut tema motoru):

- Şeffaf/blur üst panel + alt dock (`taskbar.c`)
- 4 sütunlu Başlat menüsü (`startmenu.c`)
- Hızlı Ayarlar (`quickctl.c`), Bildirim merkezi, Ağ/Wi-Fi paneli (`network_panel.c`)
- Kilit ekranı + çoklu kullanıcı (`lock.c`, `auth.c`)
- Pencereli masaüstü (`windows.c`), animasyonlar (`dsk_util.c`/`clock.c` zamanlayıcı)
- OOBE (`oobe.h`), duvar kâğıdı (`wallpaper.c`), tema/renkler (`theme/adl_wolf.c`)
- Türkçe UTF-8 (mevcut %100 UTF-8 + TR-Q/TR-F klavye tabloları)
- Gömülü uygulamalar: Terminal, Dosya Yöneticisi, Ayarlar, Hesap(Şafak), Metin(Mürekkep),
  Hesap makinesi(Abaküs), Foto/Medya(Sahne), Tarayıcı(Mercek/Firefox), Takvim, Görev
  Yöneticisi, DuckStore, Asistan

Sistem:

- APT/dpkg, systemd, NetworkManager, PipeWire, Mesa, udev (Debian stable)
- BIOS + UEFI açılış (GRUB2), GPT, Secure Boot hazırlığı (shim + imzalı GRUB)
- ext4, NVMe/SATA, USB, Wi-Fi/BT, Ethernet, NVIDIA/Intel/AMD GPU, VirtIO
- Kurulabilir + Live ISO, Windows ile dual-boot

## 5. Riskler ve kararlar

| Risk | Karar |
|---|---|
| LVGL kabuğu ring-0'da; libc yok | Port katmanı yazılır (`linux/` altı): SDL2 (geliştirme/test) ve DRM/KMS+libinput (hedef) backend'leri. UI koduna dokunulmaz. |
| `.wlf` ikilileri Arctian syscall'ları kullanıyor | Aşama 4'te loader + `wolf_api_t` köprüsü; dönüştürülemeyenler ELF64'e yeniden derlenir. |
| Compositor yazımı büyük iş | Mevcut `arctian_wayland.c` tel protokol kodu temel alınır; önce SDL2 kabuk çalışır, compositor sonra gelir. |
| "Sahte masaüstü" riski | Her aşamada QEMU kanıtı (ekran görüntüsü/serial log) şart; çalışmayan özellik belgelenir, gösterilmeye çalışılmaz. |
| Debian'ın default görünümü sızması | Hiçbir GNOME/KDE/XFCE paketi kurulmaz; GRUB, motd, os-release, hostname, splash tamamen Arctian. |
| Eski kod kaybı | Hiçbir legacy dosya silinmez; migrasyon bitene kadar yerinde durur (README'de işaretlenir). |
