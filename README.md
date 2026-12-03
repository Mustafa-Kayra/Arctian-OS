# Arctian OS 1.3

**x86_64 mimarisi için sıfırdan yazılmış, Hibrit BIOS + UEFI önyüklemeli, çok çekirdekli (SMP) masaüstü işletim sistemi.**

Kendi önyükleyicisi (MBR / El Torito / UEFI PE-COFF + Live-USB RAMDisk), kendi 64-bit çekirdeği (`CR0.WP` + `NX` + `IST1` + RO-ELF Sayfa Önbelleği), **65.536** dosyaya ölçeklenen çoklu-extent **AFS v7** dosya sistemi (`afs_write_at` + atomik değişim), **xHCI USB 3.0 + FAT32 RW / exFAT**, kendi **IPv4/IPv6 + 128 KB TCP + USB CDC-ECM/RNDIS Tethering + TLS 1.3** ağ yığını, **VirtIO / Intel / NVIDIA / BGA (VBoxVGA/VMSVGA)** ekran sürücüleri + SIMD VRAM aktarımı, **Intel HDA / VirtIO-Sound / AC'97** ses + Ring-3 POSIX `/dev/dsp` altyapısı, **60 FPS LVGL** tabanlı %100 UTF-8 Türkçe masaüstü kabuğu, **Ring-3 POSIX ELF64 + `.wlf` (`WLF_FLAG_RING3_ELF`)** uygulama yalıtım katmanı ve **Arctian Shield** güvenlik alt sistemi tek depoda, harici bir çekirdek veya Linux katmanı olmadan sıfırdan geliştirilmiştir.

**Sürüm: 1.3** — tek kaynak: [`version.json`](version.json)

[![İndir — GitHub Releases (Arctian OS 1.3 ISO)](https://img.shields.io/badge/İndir-GitHub%20Releases%20(Hibrit%20BIOS%20%2B%20UEFI%20ISO)-0ea5e9?style=for-the-badge&logo=github)](https://github.com/withermen/Arctian-OS/releases/latest)
[![Mimari](https://img.shields.io/badge/Mimari-x86__64%20SMP-1e293b?style=for-the-badge)](docs/mimari.md)
[![Lisans](https://img.shields.io/badge/Lisans-CC%20BY%204.0-22c55e?style=for-the-badge)](LICENSE)

![Arctian OS 1.3 Showcase](docs/media/00_hero_banner.png)

> **Doğrudan İndir & İncele ([GitHub Releases — `latest`](https://github.com/withermen/Arctian-OS/releases/latest)):**
> Derlemeyle uğraşmadan doğrudan önyüklenebilir **`arctian-1.3.iso`** (Hibrit BIOS + UEFI ve Dual-Boot kurulum ISO'su), **`arctian-1.3-debug.iso`** (kurulumsuz, tek komutla doğrudan masaüstüne açılan önizleme ISO'su), **imzalı `1.2 → 1.3` OTA güncelleme paketi (`update.txt`)** ve **`SHA256SUMS.txt`** dosyalarını GitHub Releases sayfasından indirebilirsiniz.
>
> *Not:* Yayın ISO'sunda (`arctian-1.3.iso`) **"Canlı Masaüstünü Dene"** (*Try Live Desktop*) düğmesi yoktur; doğrudan grafiksel BIOS/UEFI + Dual-Boot kurulum sihirbazına açılır. Kurulum yapmadan masaüstünü tek komutla görmek için **`arctian-1.3-debug.iso`** kullanın.

---

## Çalışan Sistemden Gerçek Görüntüler (QEMU)

Aşağıdaki tüm ekran görüntüleri doğrudan QEMU üzerinde çalışan Arctian OS sisteminden alınmıştır.

| Kurulum Sihirbazı (`install/`) | v1.3 Masaüstü & Adaptif Dock |
|---|---|
| ![Hibrit Canlı ISO Kurulum Sihirbazı](docs/media/01_installer_5gb_gpt.png) | ![Arctian OS 1.3 Masaüstü ve Adaptif Dock](docs/media/02_desktop_v13.png) |
| **Grafiksel BIOS/UEFI + Dual-Boot kurulum sihirbazı:** 5.0 GiB (`10.485.760` sektör) alt sınır denetimi, temiz UEFI kurulumunda GPT + 64 MB FAT32 ESP (`BOOTX64.EFI` + `KERNEL.ELF`), mevcut Windows/Linux bölümlerini koruyan **"Yanına Kur (Dual-Boot)"** modu, Türkçe bitmap font ve PS/2 fare desteği ([`install/installer.c`](install/installer.c), [`install/inst_ui.h`](install/inst_ui.h)). | **Arctian OS 1.3 masaüstü kabuğu:** Adaptif dock, üst sistem çubuğu, küçültülmüş imleç, maksimize pencerelerde tek üst çubuk görünümü, 60 Hz Ring-3 pencere birleştirme ve kirli dikdörtgen (dirty-rect) SIMD VRAM aktarımı ([`desktop/main.c`](desktop/main.c), [`desktop/taskbar.c`](desktop/taskbar.c), [`kernel_plus/drivers/gpu_simd.c`](kernel_plus/drivers/gpu_simd.c)). |

| Ring-3 `.wlf` Geliştirici Araçları & `rm` Koruması | Arctian Shield Antivirüs & Güvenlik Kilidi |
|---|---|
| ![Ring-3 .wlf Geliştirici Araçları](docs/media/05_ring3_devtools.png) | ![Arctian Shield EICAR Tespiti](docs/media/06_arctian_shield.png) |
| **Ring-3 `.wlf` geliştirici ekosistemi:** Tek üst çubuklu Ring-3 `terminal.wlf` içinde çalışan `python.wlf`, `lua.wlf`, `sqlite3.wlf`, `make.wlf` (GNU Make 4.4.1) ve `rm /apps/python.wlf` komutunu `Operation not permitted` ile engelleyen 3 katmanlı sistem uygulaması silme koruması ([`sdk/userland/`](sdk/userland/), [`lib/afs.h`](lib/afs.h)). | **Arctian Shield & Ayarlar koruması:** `C:/indirilenler/eicar.com` üzerinde gerçek zamanlı EICAR test imzası tespiti (`EICAR.Test.Signature`), `C:/karantina/` karantina akışı, yıkıcı komut ve ELF64 RWX sezgiseli, güvenlik duvarı ve shield ayarları için parola + 10 dakika (`600000 ms`) zorunlu bekleme kilidi ([`kernel_plus/system/av.c`](kernel_plus/system/av.c), [`desktop/apps/settings/main.c`](desktop/apps/settings/main.c)). |

| Ring-3 `doom.wlf` Tam Ekran + Pointer Lock | "RAM Doldu!" OOM Kurtarma Ekranı |
|---|---|
| ![DOOM Ring-3 Tam Ekran](docs/media/07_doom_fullscreen.png) | ![RAM Doldu OOM Kurtarma Ekranı](docs/media/03_ram_doldu_oom.png) |
| **Ring-3 `doom.wlf` (`third_party/doomgeneric/`):** Statik-PIE Ring-3 ELF64 `.wlf` paketi olarak çalışan DOOM (`doom1.wad`), tek üst çubuklu tam ekran pencere ve fare kilitli (Pointer Lock) girdi yönlendirmesi ([`sdk/doom/doomgeneric_arctian.c`](sdk/doom/doomgeneric_arctian.c)). | **Güç Menüsü tarzı "RAM Doldu!" kurtarma ekranı:** Bellek kritik eşiğe ulaştığında kullanıcı/WLF/POSIX süreçlerini dondurur (`oom_freeze_apps`), RAM kullanımına göre sıralar; görev sonlandırma, sisteme dönüş (`oom_thaw_apps`) veya yeniden başlatma sunar ([`desktop/oom_ui.c`](desktop/oom_ui.c)). |

---

## Kendin 30 Saniyede Test Et

[GitHub Releases](https://github.com/withermen/Arctian-OS/releases/latest) üzerinden ISO'yu indirip aşağıdaki tek satırlık komutlarla **Arctian OS 1.3**'ü kendi makinenizde doğrudan başlatabilirsiniz.

### 1. QEMU (BIOS — Hızlı Masaüstü Önizlemesi veya Tam Kurulum)

**Debug ISO (`arctian-1.3-debug.iso`)** kurulumu atlayıp doğrudan masaüstünü açar; **Release ISO (`arctian-1.3.iso`)** ise en az **5.0 GiB** hedef disk üzerinde grafiksel BIOS/UEFI + Dual-Boot kurulum sihirbazını başlatır ("Canlı Masaüstünü Dene" düğmesi bulunmaz):

```sh
# Seçenek A — Hızlı önizleme (kurulum adımını atlayıp doğrudan masaüstüne açılır):
qemu-system-x86_64 -cdrom arctian-1.3-debug.iso -boot d -m 2048M -smp 4 -vga none -device virtio-gpu-pci -nic user,model=virtio-net-pci -device intel-hda -device hda-duplex -serial stdio

# Seçenek B — Release ISO ile tam grafiksel kurulum (8 GB hedef disk ile):
qemu-img create -f raw arctian-disk.img 8G && qemu-system-x86_64 -cdrom arctian-1.3.iso -drive file=arctian-disk.img,format=raw -boot d -m 2048M -smp 4 -vga none -device virtio-gpu-pci -nic user,model=virtio-net-pci -device intel-hda -device hda-duplex -serial stdio
```

### 2. QEMU (UEFI / OVMF)

`arctian-1.3.iso` çift El Torito + ISOHybrid GPT düzeniyle hem BIOS hem UEFI'den doğrudan önyüklenir (`OVMF_CODE.fd` yolu dağıtıma göre `/usr/share/OVMF/OVMF_CODE_4M.fd` veya `/usr/share/edk2/x64/OVMF_CODE.4m.fd` olabilir):

```sh
# UEFI önizleme (Debug ISO):
qemu-system-x86_64 -bios /usr/share/OVMF/OVMF_CODE_4M.fd -cdrom arctian-1.3-debug.iso -m 2048M -smp 4 -vga std -nic user,model=virtio-net-pci -serial stdio

# UEFI tam SSD/GPT+ESP kurulumu ve doğrudan UEFI diskten açılış testi:
qemu-img create -f raw arctian-uefi.img 8G && qemu-system-x86_64 -bios /usr/share/OVMF/OVMF_CODE_4M.fd -cdrom arctian-1.3.iso -drive file=arctian-uefi.img,format=raw,if=none,id=hd -device ahci,id=ahci -device ide-hd,drive=hd,bus=ahci.0 -m 2048M -smp 4 -vga std -nic user,model=virtio-net-pci -serial stdio
```

### 3. VirtualBox ve Gerçek Donanım (USB Bellek)

- **VirtualBox:** Tür olarak `Other -> Other/Unknown (64-bit)` seçin, **2 GB RAM / 2–4 CPU**, **VMSVGA** veya **VBoxVGA/VBoxSVGA** (ilk kare `Y_OFFSET` düzeltmesi dahil), en az **6–8 GB sabit disk** oluşturun ve `arctian-1.3.iso` dosyasını optik sürücüye bağlayın (UEFI için *Enable EFI* açılabilir).
- **Gerçek PC USB (Rufus / Ventoy / `dd`):**
  - **UEFI Secure Boot Notu:** `BOOTX64.EFI` imzasız olduğu için gerçek donanımda UEFI önyüklemesi öncesinde BIOS/UEFI ayarlarından **Secure Boot**'u kapatın.
  - **Windows (Rufus):** `arctian-1.3.iso` dosyasını seçin; sorulduğunda **DD Image (DD Yansıması)** modunda yazdırın veya doğrudan **Ventoy** USB belleğine kopyalayın.
  - **Linux (`dd`):** `sudo dd if=arctian-1.3.iso of=/dev/sdX bs=4M status=progress oflag=sync`

---

## Mühendislik Kanıtı: Her Özellik Gerçek Kaynak Koduna Bağlı

Her alt sistem doğrudan bu depodaki gerçek C/C++/Assembly kaynak dosyalarıyla belgelenmiştir ve QEMU/OVMF testlerinde doğrulanmıştır.

| Alt Sistem | Uygulanan Teknik Özellik & 1.3 Yenilikleri | Gerçek Kaynak Kodu |
|---|---|---|
| **Önyükleme (BIOS + UEFI)** | Yapay bekleme/sahte boot mesajları kaldırılmış temiz MBR (`stage1.asm`), El Torito ISO + **Hibrit UEFI PE/COFF** (`BOOTX64.EFI`): OVMF GOP framebuffer (`>4 GB`), ACPI RSDP (`0x7100`), ESP'den `KERNEL.ELF` okuma, `ExitBootServices`, Live-USB RAMDisk staging, ISOHybrid GPT/MBR ISO | [`boot/stage1.asm`](boot/stage1.asm), [`boot/stage1_iso.asm`](boot/stage1_iso.asm), [`boot/stage2.asm`](boot/stage2.asm), [`boot/uefi/loader.c`](boot/uefi/loader.c), [`boot/uefi/elf_jump.c`](boot/uefi/elf_jump.c), [`boot/uefi/fs.c`](boot/uefi/fs.c), [`tools/arctianpack.py`](tools/arctianpack.py) |
| **UEFI Kurulum & Dual-Boot** | Temiz kurulumda GPT + **64 MB FAT32 ESP** (`BOOTX64.EFI` + `KERNEL.ELF`) ile kurulum sonrası doğrudan UEFI SSD önyükleme; mevcut Windows/Linux bölümlerini ve ESP'yi koruyan **"Yanına Kur (Dual-Boot)"** modu; Türkçe bitmap font + PS/2 fare; OOM **"RAM Doldu!"** kurtarma | [`install/installer.c`](install/installer.c), [`install/inst_ui.h`](install/inst_ui.h), [`desktop/oom_ui.c`](desktop/oom_ui.c) |
| **Girdi & Tam UTF-8 Klavye** | `TR-Q`, `TR-F`, `EN-Q` tam Unicode UTF-8 haritaları (`ğ, Ğ, ü, Ü, ş, Ş, ı, İ, ö, Ö, ç, Ç, €, ₺`), Synaptics mutlak koordinat + iki parmak kaydırma, Intel LPSS **I2C-HID** sürücüsü, oyunlar için Pointer Lock | [`kernel_plus/drivers/keyboard.c`](kernel_plus/drivers/keyboard.c), [`kernel_plus/drivers/mouse.c`](kernel_plus/drivers/mouse.c), [`kernel_plus/drivers/i2c_hid.h`](kernel_plus/drivers/i2c_hid.h) |
| **Depolama, AFS v7 & Şifreleme** | **65.536 dosya** kapasiteli dinamik inode bloklu + **çoklu-extent** (`EXT7`) **AFS v7** (`afs_write_at`, atomik `afs_rename_replace`), `AFS_INODE_PROTECTED` (`0x02`) sistem koruması, `uid/gid/mode` yalıtımı, GPT/MBR keşfi, `diskcrypt` AES-256-XTS + HMAC-SHA256; AHCI 64-PRDT & NVMe PRP-List DMA | [`lib/afs.c`](lib/afs.c), [`lib/afs.h`](lib/afs.h), [`lib/storage.c`](lib/storage.c), [`kernel_plus/system/diskcrypt.c`](kernel_plus/system/diskcrypt.c), [`lib/blk_ahci.c`](lib/blk_ahci.c), [`lib/blk_nvme.c`](lib/blk_nvme.c) |
| **USB 3.0 xHCI & Taşınabilir Diskler** | Çalışan **xHCI USB 3.0** (`qemu-xhci` doğrulamalı), USB HID klavye/fare + USB MSD + USB CDC-ECM/RNDIS Tethering; MBR/GPT bölümlü **FAT32 okuma & yazma** + UTF-8 Türkçe LFN, **exFAT okuma** ve `D:/` sıcak takma (*hot-plug*) | [`kernel_plus/drivers/usb_xhci.c`](kernel_plus/drivers/usb_xhci.c), [`kernel_plus/drivers/usb_hid.c`](kernel_plus/drivers/usb_hid.c), [`kernel_plus/drivers/usb_msd.c`](kernel_plus/drivers/usb_msd.c), [`lib/fat32.c`](lib/fat32.c), [`lib/exfat.h`](lib/exfat.h), [`kernel_plus/system/volfs.c`](kernel_plus/system/volfs.c) |
| **Bellek & Çok Çekirdek (SMP)** | Per-CPU sayfa çerçeve önbelleği, RO-ELF sayfa önbelleği, 2 MB huge page, `PAT=WC` VRAM eşlemesi, VMA bölme/birleştirme; MADT/x2APIC SMP (`-smp 4`), per-CPU run-queue + kilit-sıralı work-stealing, gerçek süreç RAM/CPU metrikleri | [`main_kernel/paging.c`](main_kernel/paging.c), [`main_kernel/vmm_space.c`](main_kernel/vmm_space.c), [`kernel_plus/system/apboot.c`](kernel_plus/system/apboot.c), [`kernel_plus/system/sched.c`](kernel_plus/system/sched.c), [`kernel_plus/system/proc.c`](kernel_plus/system/proc.c) |
| **Grafik, SIMD Blit, Ses & Güç** | VirtIO-GPU 2D, BGA (`VBoxVGA`/`VMSVGA`), **Intel PWM parlaklık**, NVIDIA BAR1 WC; SSE2/AVX2 **dirty-rect SIMD VRAM aktarımı** (dikdörtgen başına tek `sfence`); **Intel HDA** / **VirtIO-Sound** / Ring-3 `/dev/dsp`; ACPI SMBus ve güvenli S3 uyku koruması | [`kernel_plus/drivers/gpu.c`](kernel_plus/drivers/gpu.c), [`kernel_plus/drivers/gpu_simd.c`](kernel_plus/drivers/gpu_simd.c), [`kernel_plus/drivers/gpu_bga.c`](kernel_plus/drivers/gpu_bga.c), [`kernel_plus/drivers/gpu_intel.c`](kernel_plus/drivers/gpu_intel.c), [`kernel_plus/drivers/hda.c`](kernel_plus/drivers/hda.c), [`kernel_plus/drivers/virtio_snd.c`](kernel_plus/drivers/virtio_snd.c), [`kernel_plus/drivers/acpi.c`](kernel_plus/drivers/acpi.c) |
| **Ağ, TLS 1.3 & Gerçek PC NIC'ler** | Gerçek donanım register/DMA **RTL8169**, Intel **I225/I219-V/I226-V** + 64-bit **e1000**, VirtIO-Net, `ath9k` WPA2/CCMP, `iwl_ax201` UMAC/WPA2, **IPv4/IPv6 Dual-Stack**, 128 KB TCP, mbedTLS **TLS 1.3** | [`kernel_plus/drivers/rtl8169.c`](kernel_plus/drivers/rtl8169.c), [`kernel_plus/drivers/e1000.c`](kernel_plus/drivers/e1000.c), [`kernel_plus/drivers/iwl_ax201.c`](kernel_plus/drivers/iwl_ax201.c), [`kernel_plus/drivers/ath9k.c`](kernel_plus/drivers/ath9k.c), [`kernel_plus/drivers/net.c`](kernel_plus/drivers/net.c), [`kernel_plus/net/tcp.c`](kernel_plus/net/tcp.c), [`kernel_plus/tls/https.c`](kernel_plus/tls/https.c) |
| **`.wlf = Ring-3 .exe` & POSIX** | Linux x86-64 `SYSCALL/SYSRET`, static-PIE ELF64 yükleyici, `fork`/`vfork`/`execve`/`clone`/`futex`/`epoll`/`AF_UNIX`/`AF_INET`, **musl 1.2.5 + libstdc++ 14.2**; `WLF_FLAG_RING3_ELF` (`0x0400`) ile 18 bağımsız RSA-2048 imzalı Ring-3 `.wlf` + 5 geriye uyumlu Ofis `.wlf`; `sdk/sdl/` (`libarctian_sdl2.a`) | [`include/arctian/wlf.h`](include/arctian/wlf.h), [`main_kernel/wlf_user.c`](main_kernel/wlf_user.c), [`kernel_plus/posix/posix_syscall.c`](kernel_plus/posix/posix_syscall.c), [`kernel_plus/posix/posix_elf.c`](kernel_plus/posix/posix_elf.c), [`desktop/posix_win.c`](desktop/posix_win.c), [`sdk/sdl/build_sdl.sh`](sdk/sdl/build_sdl.sh), [`sdk/userland/pack_wlf_apps.sh`](sdk/userland/pack_wlf_apps.sh) |
| **Arctian Shield & Güvenlik** | 3 katmanlı sistem silme koruması (`AFS_INODE_PROTECTED` + `WLF_FLAG_SYSTEM` + UI kilidi), Ring-3 izin & onay kapısı (`sec_consent_gate_proc` + `consent_ask`), yerleşik antivirüs (EICAR + yıkıcı komut + ELF64 `PT_LOAD` RWX sezgisel + `C:/karantina/`), Ayarlar parola + 10 dakika bekleme kilidi (`SHIELD_COOLDOWN_MS = 600000`) | [`kernel_plus/system/av.c`](kernel_plus/system/av.c), [`kernel_plus/system/av.h`](kernel_plus/system/av.h), [`kernel_plus/system/caps.c`](kernel_plus/system/caps.c), [`desktop/consent.c`](desktop/consent.c), [`desktop/apps/settings/main.c`](desktop/apps/settings/main.c) |

---

## Ring-3 `.wlf` Uygulama Mimarisi (`.wlf = Ring-3 .exe`), SDL2 & Güvenlik

### 1. `.wlf = Ring-3 .exe` (`WLF_FLAG_RING3_ELF = 0x0400`)

Arctian OS 1.3 ile `.wlf` paket biçimi [`include/arctian/wlf.h`](include/arctian/wlf.h) içinde tanımlanan `WLF_FLAG_RING3_ELF` (`0x0400`) bayrağı sayesinde doğrudan statik-PIE Ring-3 ELF64 ikilisi taşıyacak biçimde genişletilmiştir. Tüm paketler CRC doğrulaması ve RSA-2048 imzası ile paketlenir ([`sdk/userland/pack_wlf_apps.sh`](sdk/userland/pack_wlf_apps.sh), [`store/common/wlflib.py`](store/common/wlflib.py)):

- **18 Bağımsız Ring-3 `.wlf` Uygulaması & Aracı (`sdk/userland/`, `sdk/doom/`, `sdk/sdl/`):**
  - **Masaüstü & Medya:** `terminal.wlf` (çok sekmeli Ring-3 POSIX kabuğu), `dosya.wlf`, `metin.wlf`, `sistem.wlf`, `foto.wlf` (PNG/JPG/GIF/BMP/TGA/PPM), `medya.wlf` (MP3/WAV, `/dev/dsp` ses çıkışı), `takvim.wlf`, `hesap.wlf`.
  - **Geliştirici & CLI Araçları:** `busybox.wlf`, `tcc.wlf`, `python.wlf` (MicroPython), `lua.wlf` (Lua 5.4.7), `sqlite3.wlf` (SQLite 3.54.1), `make.wlf` (GNU Make 4.4.1), `nano.wlf`, `fetch.wlf` (Mbed TLS ile HTTPS / TLS 1.3).
  - **Oyunlar & SDL2 Uyumluluk Katmanı:** [`sdk/sdl/`](sdk/sdl/) altında derlenen **`libarctian_sdl2.a`** SDL2 uyumluluk katmanı, bunun üzerinde çalışan `raycaster.wlf` ve `third_party/doomgeneric/` tabanlı tam ekran + Pointer Lock destekli `doom.wlf` ([`sdk/doom/doomgeneric_arctian.c`](sdk/doom/doomgeneric_arctian.c)).
- **Geriye Dönük Uyumluluk (`sdk/office/`):** ISO ile hazır gelen 5 Ofis `.wlf` uygulaması (**Şafak** `safak.wlf`, **Mürekkep** `murekkep.wlf`, **Abaküs** `abakus.wlf`, **Sahne** `sahne.wlf`, **Mercek** `mercek.wlf`) ortak Aç/Farklı Kaydet dosya seçicisi ([`sdk/office/office_picker.h`](sdk/office/office_picker.h)) ile çalışmaya devam eder.

### 2. Arctian Shield & Güvenlik

- **3 Katmanlı Sistem Uygulaması Silme Koruması:** Çekirdek AFS katmanında `AFS_INODE_PROTECTED` (`0x02`, [`lib/afs.h`](lib/afs.h)), `.wlf` paket başlığında `WLF_FLAG_SYSTEM` (`0x0800`, [`include/arctian/wlf.h`](include/arctian/wlf.h)) ve masaüstü / Ayarlar / Dosya Yöneticisi arayüz denetimleri birlikte çalışarak sistem uygulamalarının silinmesini engeller.
- **Ring-3 POSIX İzin & Onay Kapısı:** `sec_consent_gate_proc()` ve `consent_ask()` ([`kernel_plus/system/av.h`](kernel_plus/system/av.h), [`desktop/consent.c`](desktop/consent.c)) dosya yolu (`SEC_T_PATH`), çalıştırma (`SEC_T_EXEC`) ve ağ (`SEC_T_NET`) erişimlerini kullanıcı onayına bağlar.
- **Arctian Shield Antivirüs ([`kernel_plus/system/av.c`](kernel_plus/system/av.c)):** EICAR test imzası (`EICAR.Test.Signature`), yıkıcı komut kalıpları ve ELF64 `PT_LOAD` RWX segment sezgiseli ile çalıştırma öncesi/manuel tarama yapar; tespit edilen dosyaları `C:/karantina/` altına taşır.
- **Ayarlar Koruma Kilidi ([`desktop/apps/settings/main.c`](desktop/apps/settings/main.c)):** Antivirüs veya sıkı izin korumasını kapatma/değiştirme işlemleri için yerel hesap parolası ve zorunlu **10 dakika (`600000 ms`)** bekleme kilidi (`SHIELD_COOLDOWN_MS`) uygulanır.

### 3. Masaüstü UX, Performans & WebKit

- **Görüntüleme & Birleştirme Performansı:** Kirli dikdörtgen (dirty-rect) SIMD VRAM aktarımı (dikdörtgen başına tek `sfence`, [`kernel_plus/drivers/gpu_simd.c`](kernel_plus/drivers/gpu_simd.c)), 60 Hz Ring-3 pencere kare birleştirme, CPU-0 UI önceliği, `clock_tick()` içinde `1000 ms` RTC okuma kısıtlaması ([`desktop/clock.c`](desktop/clock.c)), küçültülmüş imleç ve maksimize pencerelerde tek üst çubuk görünümü ([`desktop/windows.c`](desktop/windows.c)).
- **Masaüstü Kabuğu & Yerleşik Araçlar (`desktop/`):** 4 adımlı OOBE ilk kurulum sihirbazı ([`desktop/oobe.h`](desktop/oobe.h)), çoklu kullanıcı oturumları ve kilit ekranı ([`desktop/lock.c`](desktop/lock.c)), hızlı ayarlar + PNG ekran görüntüsü ([`desktop/quickctl.c`](desktop/quickctl.c)), UEFI ESP destekli A↔B Slot OTA güncelleme ([`desktop/update.c`](desktop/update.c)), DuckStore ([`desktop/apps/duckstore/main.c`](desktop/apps/duckstore/main.c)) ve çoklu sekmeli **WPE WebKit** tarayıcısı ([`sdk/webkit/arctian_webkit_browser.cpp`](sdk/webkit/arctian_webkit_browser.cpp)).

---

## Kaynaktan Derleme

Windows üzerinde WSL Debian kullanarak tek adımda derlemek için:

```bat
build.bat
```

Linux / WSL üzerinde doğrudan derlemek için (`tools/build-release.sh` aracılığıyla ext4 üzerinde derleyip `build/` altına kopyalar veya doğrudan `make pack` çalıştırır):

```sh
make -j4 pack          # Release Hibrit BIOS + UEFI ISO: build/arctian.iso ve build/arctian.img
make debug             # Kurulum ve hesap ekranlarını atlayan test ISO'su: build/arctian-debug.iso
make efi               # Yalnızca UEFI önyükleyici: build/uefi/BOOTX64.EFI
```

Ayrıntılı derleme araçları, `SELFTEST=1`, `WFL_SELFTEST=1` ve QEMU test hedefleri (`test-uefi`, `test-smp`, `test-isolation`, `test-net`): [docs/derleme.md](docs/derleme.md).

---

## Kendi Uygulamanı Yazmak

**1) `.wlf` uygulaması (`libWolf`):**

```sh
cd sdk/examples/merhaba
../../wf build merhaba
```

Ofis uygulamaları (`sdk/office/`) ve üçüncü parti paketler bu yolla derlenir; sistemde `wf install <paket>` ile kurulur. SDK ayrıntıları: [sdk/README.md](sdk/README.md).

**2) C / C++20 POSIX ELF64 & SDL2 uygulaması (`sdk/toolchain/`, `sdk/sdl/`):**

```sh
bash sdk/toolchain/build-toolchain.sh     # pure-musl 1.2.5 + libstdc++ 14.2 sysroot
bash sdk/sdl/build_sdl.sh                 # libarctian_sdl2.a SDL2 uyumluluk katmanı
sdk/toolchain/arctian-cxx -O2 app.cpp -o app.elf
# Arctian terminalinde:
elfrun C:/yol/app.elf
```

Pencereli Ring-3 uygulamalar için [`sdk/toolchain/include/arctian/gfx.h`](sdk/toolchain/include/arctian/gfx.h) paylaşımlı ARGB8888 tuval + pano + olay köprüsü sağlar. Gömülü API referansı: [docs/uygulama-gelistirme.md](docs/uygulama-gelistirme.md).

---

## Depo Yapısı

```
boot/          stage1 (MBR), stage1_iso (El Torito), stage2 (NASM) ve uefi/ (PE/COFF EFI)
main_kernel/   GDT/IDT, sayfalama (VMM3), vmm_space, modül yükleyici, syscall, ring3 & wlf_user
install/       grafiksel disk seçici (inst_ui.h), UEFI/GPT+ESP, Dual-Boot, Türkçe font & fare
kernel_plus/   drivers/ (GPU/SIMD, HDA/VirtIO-Snd, xHCI/HID/MSD, RTL8169/e1000/AX201/ath9k, I2C-HID), net/, tls/, system/ (av.{c,h}, caps, sched, ...), posix/
desktop/       masaüstü kabuğu (LVGL), OOBE (oobe.h), oom_ui, consent, gömülü uygulamalar, .wlf VM, posix_win köprüsü
lib/           AFS v7, FAT32 RW, exFAT RO, miniz ZIP, imgdec, blok katmanı (AHCI/NVMe/ATA), PNG/SVG, serial/klog
include/       kamu başlıkları (asi.h, app.h, wlf.h, posix_gfx.h, memory_map.h, ...)
sdk/           libWolf SDK, wf CLI, office/ (5 uygulama + office_picker.h), userland/ (18 Ring-3 .wlf), sdl/ (libarctian_sdl2.a), doom/, toolchain/, webkit/
store/         DuckStore sunucusu (feed + web market), wlflib.py ve dağıtım dosyaları
tools/         arctianpack.py (Hibrit ISO/IMG + Ofis .wlf + UEFI ESP), imzalama, sig_keygen.py, build-release.sh
tests/         uefi/, smp/, isolation/ ve posix/test_suite.cpp doğrulama paketleri
design/        arayüz şartnamesi, duvar kağıdı, logo, fontlar ve açılış animasyonu görselleri
third_party/   LVGL, mbedTLS, doomgeneric ve ürün yazılımı (bkz. third_party/README.md)
docs/          mimari, derleme, uygulama geliştirme, durum defteri, bilinen hatalar ve media/
```

---

## Belgeler

- [docs/mimari.md](docs/mimari.md) — modüller, bellek haritası, önyükleme akışı, AFS v7, `.wlf` ve Ring-3 POSIX alt sistemi
- [docs/derleme.md](docs/derleme.md) — gereken araçlar, `make` hedefleri, `sdk/toolchain/` kurulumu, ISO ve QEMU doğrulaması
- [docs/uygulama-gelistirme.md](docs/uygulama-gelistirme.md) — gömülü ASI/LVGL API'si, `.wlf` geliştirme ve Ring-3 C++20/POSIX arayüzü
- [CHANGELOG.md](CHANGELOG.md) — sürüm kayıtları (1.3 dahil)
- [docs/1.0-durum.md](docs/1.0-durum.md) — durum defteri, ölçümler ve sınırlar

---

## Bilinen Sınırlar

- **Canlı RAM masaüstü yok (Release ISO):** Release ISO (`arctian-1.3.iso`) **"Canlı Masaüstünü Dene"** (*Try Live Desktop*) düğmesi içermez; doğrudan grafiksel BIOS/UEFI + Dual-Boot kurulum sihirbazını açar. Kurulumsuz tek komutla masaüstü önizlemesi için Releases sayfasındaki **`arctian-1.3-debug.iso`** kullanılabilir.
- **UEFI Secure Boot:** `BOOTX64.EFI` imzasız olduğu için gerçek UEFI donanımda önyükleme yapmadan önce firmware ayarlarından **Secure Boot** devre dışı bırakılmalıdır.
- **WPE WebKit medya/video:** Statik `libWPEWebKit-2.0.a` derlemesinde GStreamer ve video oynatma devre dışıdır (`build_webkit_browser.sh`); buna karşılık Ring-3 POSIX `/dev/dsp` OSS PCM ses akışı yerel ve POSIX uygulamalar için çalışır.
- **Kablosuz ağ (AX201):** `ath9k` çoklu hız + WPA2/CCMP uçtan uca çalışır; Intel `iwl_ax201` UMAC tarama/WPA2 kod yolu gerçek bare-metal RF donanımında doğrulama gerektirir.
- **Yalıtım ve eşzamanlı `.wlf`:** `WLF_FLAG_RING3_ELF` paketleri ve POSIX ELF64 uygulamaları Ring-3 + ayrı CR3 (`U=0`, `W^X`) ile donanımsal yalıtımlıdır; eski `wolf_bridge` GUI köprüsü tek aktif yalıtımlı yerel `.wlf` oturumu çalıştırır, masaüstü kabuğu çekirdekle aynı adres alanındadır.
- **ACPI S3 uyku:** `acpi_enter_sleep()` yalnızca geçerli bir FACS S3 waking vector (`acpi_has_valid_waking_vector()`) varsa uyku komutunu yazar; yoksa S3'ü güvenle atlar.
- **Yerel Windows araç zinciri & geliştirme anahtarları:** `.wlf` / ELF64 derlemesi Linux veya WSL üzerinden yapılır; dağıtım öncesi [`tools/sig_keygen.py`](tools/sig_keygen.py) ile yayın anahtarlarının ayrılması önerilir. Geçmiş hata taraması: [docs/bilinen-hatalar.md](docs/bilinen-hatalar.md).

---

## Lisans

CC BY 4.0 (Atıf 4.0 Uluslararası) — tam metin: [LICENSE](LICENSE). Ticari kullanım dahil her türlü kullanımda (dağıtım, kopya, değiştirilmiş sürüm) eser sahibinin bildirilmesi zorunludur: **"Arctian OS — Copyright 2026 Wither Studio/B. Kerem Örki"**.

`third_party/` altındaki kütüphaneler (LVGL MIT; mbedTLS Apache-2.0; doomgeneric GPL-2.0) kendi lisanslarıyla gelir; bkz. [third_party/README.md](third_party/README.md).
