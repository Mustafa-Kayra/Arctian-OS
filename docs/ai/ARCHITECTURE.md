# Arctian OS: alt sistemler nerede birleşiyor?

Kaynak kesiti: [`28b0cab`](https://github.com/Mustafa-Kayra/Arctian-OS/tree/28b0cab144e3aae8982d9a3fd2a27c1ea9703118). Bu belge [mimari referansın](../mimari.md) yerine geçmez. İki çalıştırma hedefinin sınırlarını, bağımlılıklarını ve değişikliklerin hangi yollara yansıyacağını gösterir. Test durumu için [teknik rapora](PROJECT_STATE.md) bak.

## Önce hedefi ayır

| Soru | Bağımsız Arctian | Debian / Linux portu |
|---|---|---|
| Hangi komut? | Kök `make` → `all` → `pack`. `make debug` kurulum/hesap adımlarını atlayan ayrı yapılandırma. | `make -C linux/desktop-host` kabuğu derler. `make linux-iso` → `scripts/build-iso.sh` → `scripts/build-arctian-deb.sh` + Debian live-build. |
| Sistem kimin? | `boot/`, `main_kernel/` ve `kernel_plus/`. AFS ve Arctian sürücüleri. | Debian çekirdeği, initramfs, systemd; Linux dosya ve süreç hizmetleri. `packaging/arctian-desktop.service` kabuğu başlatır. |
| Ortak kabuk neye bağlanır? | `desktop.bin` çekirdek adres alanında, `asi_t` tablosu `kernel_plus/init.c` tarafından doldurulur. | `linux/desktop-host/asi_linux.c`, `main.c`, `kmsout.c` ve `evinput.c`; kullanıcı alanı süreci, SDL2 veya DRM/KMS ve evdev. |
| Firefox penceresi hangi yoldan gelir? | Ring-3 ELF yükleyicisi, SDK’daki `arctian-wayland`, Arctian grafik çağrıları. | `firefox-esr`, `packaging/arctian-wl-run` ve kabuğun içindeki libwayland sunucusu. |

Ortak yüzey: [`asi.h`](../../include/arctian/asi.h) (`ASI_VERSION = 2`), `include/arctian/app.h`, `desktop/`, `tools/gen_apps.py`, LVGL, fontlar ve tasarım verileri. Son port çalışmaları `asi_gfx_t.native_mode` ve `asi_posix_t.spawn_capture_start/poll/cancel` alanlarını ekledi. Tek sağlayıcıda olması diğerinde bulunacağı anlamına gelmez. Çağrı yerini, iki sağlayıcıyı, yapı yerleşimini ve iki derlemeyi birlikte kontrol et. `ARCTIAN_HOSTED` ile seçilen kurtarma yolu için `include/arctian/recover.h` da ortak sınırdır.

## Bağımsız hedef: açılış ve modül geçişi

1. **BIOS:** `boot/stage1.asm` (disk) veya `boot/stage1_iso.asm` (El Torito) → `boot/stage2.asm` → uzun mod ve başlangıç sayfa tabloları → `main_kernel/entry.asm`. **UEFI:** `boot/uefi/loader.c:efi_main`, GOP/ACPI bilgisi, `boot/uefi/fs.c` ile `KERNEL.ELF` ve canlı modüller, ExitBootServices ve ELF girişine geçiş. Ortak sözleşmeleri `include/arctian/bootinfo.h` ile `boot/uefi/uefi_info.h` tanımlar.
2. [`kernel_main`](../../main_kernel/main.c) seri çıktı, PIC/IDT, VMM, GDT ve syscall girişlerini kurar. `lib/media.c:media_init` disk yolunu canlı medyadan ayırır. BIOS CD’de ATAPI/ISO9660, UEFI canlı ortamında önceden RAM’e alınmış modüller de kullanılır. Diskte `media_boot_attempt` A/B durumunu değerlendirir.
3. Kurulu değilse `install` modülü çağrılabilir. `install/installer.c:install_main` normal ISO’da seçiciye girer; debug yolunda geri döner. Kurulum kodu disk bölümleri, EFI dosyaları, modüller ve başlangıç AFS düzenini oluşturur. **Seçiciye ulaşmak diske kurulumu doğrulamaz.**
4. `main_kernel/loader.c:module_load`, AMOD başlığı ve gövdesini okur; isteğe bağlı LZ4 dalı ve BSS hazırlığı vardır. Çalışan çağrı yerleri `load_addr` adresine geçer. `kernel_plus_main` sürücüleri, süreçleri, ağ hizmetlerini ve ASI tablolarını kurar; `desktop` modülünü yükler ve `desktop_main` girişine `g_asi` aktarır.

**Bağlama kuralı:** `main_kernel` 1 MiB, `install` 2 MiB, `kernel_plus` 3 MiB, `desktop` 16 MiB tabanından çalışır. [Bellek haritası](../../include/arctian/memory_map.h), dört `linker.ld`, [disk yerleşimi](../../config/layout.json), `include/arctian/amod.h` ve [paketleyici](../../tools/arctianpack.py) birlikte okunur. Ana çekirdek boot imajına girer; diğer üçü modül tablosundadır. Dizin adı tek başına bağlandığı ikiliyi söylemez: [Makefile](../../Makefile) içindeki `MAIN_C`, `KP_C` ve `*_OBJS` listelerinde `main_kernel/wlf_user.c` ile `vmm_space.c` yalnızca `kernel_plus` tarafındadır.

## Bellek, scheduler ve Ring-3

- **VMM:** `main_kernel/paging.c:vmm_init` dinamik fiziksel çerçeve havuzlarını, referans sayılarını, kimlik ve yüksek yarı eşlemelerini yönetir. `VMM_STATE_ADDR` erken ve genişletilmiş çekirdek arasında ortaktır. `lib/alloc.c` çekirdek heap’idir. `vmm_space_create` çekirdek eşlemelerinin kullanıcı bitini temizler, kullanıcı aralığını boş başlatır. `main_kernel/vmm_space.c`, `kernel_plus/posix/posix_vm.c` ve `posix_elf.c` birlikte incelenir. Harita değişimi, paylaşılan çerçeve ömrü ve diğer CPU’lardaki TLB geçersizleştirmesi tek problemdir.
- **SMP:** ACPI/MADT → `kernel_plus/system/cpu.c`, `percpu.c`, `percpu_gdt.c`, `apboot.c`, `ap_trampoline.asm`, `lapic.c`. BSP ile diğer çekirdekler aynı akıştan geçmez. `sched.c` içinde CPU 0’ın kabuk önceliği, AP hazır kuyrukları, iş çalma, `on_cpu` senkronizasyonu ve `smp_tlb_shootdown_all` vardır. `sched_switch_to` ve `switch.S` için CR3, FPU, FS/GS, çekirdek yığını ve per-CPU sahipliği birlikte korunur.
- **Süreçler:** `kernel_plus/system/{proc,thread,sync,ipc}.c` çekirdek işlerini ve testlerini barındırır. POSIX süreç/thread yaşamı, `clone`, `execve`, sinyal teslimi ve futex için `kernel_plus/posix/posix_proc.c` ayrı yoldur. Çekirdek `proc_selftest` sonucunu POSIX uyumluluğu olarak yorumlama.
- **ELF64:** `posix_spawn_elf_path` → AFS dosyası veya WLF içindeki ELF aralığı → `posix_elf_load_afs_off` ve `PT_LOAD`, `PT_INTERP`, salt okunur sayfa önbelleği → kullanıcı bağlamı. `syscall_entry.S:arctian_syscall_entry` → `posix_syscall_dispatch` → `posix_fd.c`, `posix_sock.c`, `posix_vm.c`, `posix_proc.c` veya `posix_gfx.c`. Dönüşte `posix_iret_return` ve `iretq` kullanılır. Syscall ABI benzerliği bir Linux çekirdeği bulunduğu anlamına gelmez.

## Kalıcı veri, sürücüler ve güncelleme

- **Yazma zinciri:** ASI dosya çağrıları → `caps_fs_guard_install` ile sarılan `volfs_install(afs_asi())`. POSIX FD yolu AFS işlevlerini de doğrudan çağırır. `lib/afs.c` → `lib/storage.c` / `lib/blockdev.c` → ATA, AHCI veya NVMe. `lib/fat32.c`, `lib/exfat.h` ve `kernel_plus/system/volfs.c` çıkarılabilir ortam ve hacim ayrımında önemlidir. `diskcrypt.c` ile kilitli disk durumunu hesaba kat.
- **AFS v7:** `lib/afs.h` ve `lib/afs.c`; en çok 256 × 256 inode, çoklu extent, ad indeksleri, izin ve koruma bitleri. `afs_mount` günlük tekrarı ve sürüm ayrımını, `afs_write_at` yerinde yazmayı, `afs_rename_replace` değişimi yönetir. `v7_should_flush`, `v7_commit` ve `afs_flush` farklı aşamalardır. `posix_sys_fsync` ve kapatma/yeniden başlatma yolları flush çağırır. Kurulumdaki başlangıç yapıları da `install/installer.c` içinde üretildiğinden biçim değişikliğinde ikisi birlikte doğrulanır.
- **A/B OTA:** `include/arctian/superblock.h` ile `slot.h`; göreli LBA 2048 başlık, 2049 tablo, 2050 durum, 4096 A verisi, 32768 B tablosu, 32832 B verisi, 65536 AFS başlangıcı. `desktop/update.c` imzalı manifestoyu ve etkin olmayan yuvayı, `desktop/slot.c` durum geçişini, `lib/media.c` önyükleme denemesini, `desktop/main.c` başarı işaretini yönetir. UEFI ESP’deki çekirdek güncellemesi ayrıca `kernel_plus/init.c:sys_esp_update_kernel` yolundan geçer.
- **Aygıtlar:** `kernel_plus/init.c` içindeki çağrı sırası ve `kernel_plus/drivers/` bağlama noktaları esas alınır. `pci.c` → `gpu.c` → VirtIO, Intel, NVIDIA veya BGA/firmware framebuffer yolları → `backbuffer.c` ve `gpu_simd.c`. PCI kimliği tanımak donanımsal 3B hızlandırma kanıtı değildir. `audio.c` → HDA, VirtIO-Sound, AC’97 veya PC speaker; POSIX tarafı `/dev/dsp`. `usb.c` ile xHCI/EHCI/UHCI, HID, yığın depolama ve USB ağ sınıflarını ayır.
- **Ağ:** `drivers/net.c` ve aygıt arka uçları, `lib/netdev.c`, `kernel_plus/net/` altında ARP, DHCP, IPv4/6, DNS, TCP/UDP, firewall ve arka plan işi. `kernel_plus/tls/https.c` mbedTLS istemci yapılandırmasını, `kernel_plus/posix/posix_sock.c` socket yüzeyini sağlar. Dahili paket testi gerçek RF, DHCP veya internet üzerinden TLS testi değildir.

## Uygulamadan piksele

| Biçim | Çağrı yolu ve sınır |
|---|---|
| Gömülü | `desktop/apps/*/app.json` → `tools/gen_apps.py` → `app_entry` ve LVGL. Yerel hedefte kabukla aynı Ring-0 alanı; politika denetimi donanım izolasyonu değildir. |
| Native libWolf | `sdk/build.sh` → `sdk/src/libwolf.c` + `sdk/link.ld` + `sdk/wlfpack.py`. Masaüstünde `wlf_validate`, `run_image_body`, `wlf_user_start/run`; Ring-3 `int 0x80`, `kernel_plus/system/wolf_bridge.c` ve UI kuyruğu. Bu eski GUI köprüsü tek aktif oturumu denetler. |
| Wolf bytecode | `WLF_KIND_SCRIPT` → `desktop/wlf_vm.c`. ELF veya native libWolf izolasyon akışıyla eşitleme. |
| ELF taşıyan WLF | `WLF_FLAG_RING3_ELF` → `desktop/wlf.c` içindeki `spawn_elf_path` çağrısı → POSIX ELF yolu. `sdk/toolchain/`, `sdk/userland/` ve `sdk/userland/pack_wlf_apps.sh` paket girdileridir. |

[`desktop/main.c`](../../desktop/main.c) LVGL portunu, dinamik uygulama taramasını, broker/izin kuyruklarını, giriş ve kirli alan güncellemelerini birleştirir. `desktop/posix_win.c` ile `kernel_plus/posix/posix_gfx.c`, [grafik ABI’si](../../include/arctian/posix_gfx.h) üzerinden kullanıcı pencerelerini birbirine bağlar.

**İki Wayland yolu:** `sdk/wayland/arctian_wayland.c` yerel istemcileri `wl_shm` ve Arctian grafik çağrılarına bağlar. `sdk/firefox/firefox_launcher.c` paketi hazırlar ve bu sunucuyu arar. Linux portundaki `wayland_srv.c` ile `wl_shell.c` farklı bir uygulamadır: `launch_firefox`, `arctian-wl-run` üzerinden `firefox-esr` çalıştırmayı dener. Kod veya test kanıtlarını bu iki yol arasında aktarma.

**Güvenlik katmanları:** `desktop/sig.c` imza denetimini, `desktop/wlf.c:wlf_validate` paket biçimi ve bütünlüğünü, `kernel_plus/system/caps.c` yetki ve dosya politikasını, `sec_consent_gate_proc` ve `desktop/consent.c` etkileşimli onayı, `kernel_plus/system/av.c` Shield taramasını sağlar. Bunlar farklı kontrollerdir. Bir imzanın geçmesi süreç izolasyonunu, örnek Ring-3 çıktısı da eksiksiz güvenlik doğrulamasını göstermez.
