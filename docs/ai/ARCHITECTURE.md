# Arctian OS bağımlılık haritası

Bu belge, [mimari kılavuzdaki](../mimari.md) bellek ve imaj tablolarını tekrarlamaz. Bir değişikliğin hangi sınırları etkilediğini gösterir. Yollar aksi belirtilmedikçe depo köküne göredir. Kanıt kapsamı: [teknik durum](PROJECT_STATE.md).

## Birincil hedef: bağımsız x86-64 sistem

1. **İmaj sözleşmesi.** [Makefile](../../Makefile) varsayılan `all → pack` yolunda boot, main_kernel, install, kernel_plus ve desktop üretir. `ld` i386pep destekliyorsa EFI'yi de bağlar. [Paketleyici](../../tools/arctianpack.py) ve [yerleşim](../../config/layout.json) ile modüllerin linker script'leri, `lib/media.c` ve `main_kernel/loader.c` aynı ad, boyut, adres ve sektör düzenini kullanmalı. `ARCTIAN_REQUIRE_UEFI=1` ile yalnız BIOS çıktısına sessizce razı olunmasını önle.
2. **Firmware'den çekirdeğe.** BIOS disk `boot/stage1.asm` veya El Torito `stage1_iso.asm` ile `stage2.asm` üzerinden long mode'a geçer. UEFI `boot/uefi/loader.c`, `fs.c`, `rsdp.c` ve `elf_jump.c` ile GOP, ACPI, `KERNEL.ELF`, `ExitBootServices` ve devir işini yürütür. Yollar [erken çekirdekte](../../main_kernel/main.c) birleşir. `main_kernel/` altında bulunan her kaynak erken çekirdeğe bağlanmaz: `wlf_user.c` ve `vmm_space.c` `kernel_plus` içindedir.
3. **Medya ve kurulum.** Erken çekirdek PIC/IDT, VMM, GDT, syscall ve medyayı hazırlar; `media_boot_attempt()` disk yuvasını değerlendirir. Kurulu değilse `install` modülünü dener. `install/installer.c` içindeki `install_main()` debug'da veya uygun CD ortamı yoksa döner. GPT/ESP, mevcut GPT'ye ekleme ve temiz kurulum farklı yollardır. Sonrasında `kernel_plus` yüklenir.
4. **Çalışma ortamı.** [kernel_plus/init.c](../../kernel_plus/init.c) saat, scheduler, süreçler, PCI, grafik, ACPI, per-CPU durum, POSIX ve AP başlangıcını koordine eder. Sürücüler ve servisleri `asi_t` fonksiyon tablolarına bağlar; `caps_init`, `volfs_install(afs_asi())` ve `caps_fs_guard_install` sonrasında `desktop` modülüne geçer. [ASI](../../include/arctian/asi.h) modül içi işaretçi sözleşmesidir; Ring-3 syscall ABI'si değildir.

## Birlikte incelenecek alt sistemler

| Değişiklik | Kaynak zinciri ve korunacak ilişki |
|---|---|
| Bellek ve izolasyon | `main_kernel/paging.c` çerçeve ayırma, refcount ve per-CPU önbelleği yönetir. `vmm_space_create()` yeni PML4'te çekirdek girişlerinden kullanıcı bitini kaldırır. `vmm_space.c` kullanıcı aralığı ve sayfa izinlerini, `kernel_plus/posix/posix_vm.c` VMA ve eşlemeleri yönetir. `posix_elf.c` salt okunur sayfaları paylaşabilir. Map/unmap, fork, hata temizliği ve çıkış birlikte incelenmeli. |
| SMP ve zamanlama | ACPI → `kernel_plus/system/percpu.c`, `apboot.c`, `ap_trampoline.asm`, `lapic.c` → `sched.c` ve `switch.S`. BSP tick'i, AP kuyrukları, görev devralma, `on_cpu`, CR3, kernel stack ve TLS birbirine bağlıdır. `main_kernel/isr.asm`, `ring3_user.asm` ile `kernel_plus/posix/syscall_entry.S` geçişlerini birlikte kontrol et. |
| Sürücüler | `kernel_plus/drivers/pci.c` → `gpu.c` (VirtIO, Intel, NVIDIA, BGA ve framebuffer yolları), `net.c`, `usb.c`, `audio.c`. ASI grafik ve girdi hizmetleri → `desktop/port/lv_port.c`. NIC → `kernel_plus/net/` → soketler ve `kernel_plus/tls/` (mbedTLS); `/dev/dsp` → ses mikseri. Aygıt tanıma, gerçek veri aktarımı ve hızlandırma farklı kanıtlardır. |
| Disk ve AFS | `lib/blockdev.c` ve `blk_ata.c`, `blk_ahci.c`, `blk_nvme.c` → depolama ve `lib/afs.c`. AFS v7: extent, uid/gid/mode, ad dizini, ön ayırma, gecikmeli metadata ve journal. `kernel_plus/system/volfs.c` ile ASI dosya yolu ve `posix_fd.c` içindeki AFS işlemlerini ayrı izle. `fsync`/`fdatasync` ve kapanış `afs_flush()` ile kesişir. |
| Güncelleme | `desktop/update.c` manifestoyu denetler, hedef yuvayı seçer; `include/arctian/slot.h`, `lib/media.c` ve `desktop/main.c` açılış denemesi, geri dönüş ve `slot_mark_boot_ok()` sözleşmesini paylaşır. ESP, A/B modül alanı ve AFS aynı şey değildir. |

## Uygulama ve grafik yolları

- **Gömülü uygulama:** `desktop/apps/*` → kayıt tablosu → `desktop.bin`. `desktop_main()` LVGL portunu, ayarları, izinleri, tema ve pencereleri başlatır. Gömülü kod kabukla aynı ayrıcalık alanındadır. [Uygulama kılavuzu](../uygulama-gelistirme.md) ve [SDK](../../sdk/README.md) farklı uygulama modellerini anlatır.
- **Klasik native WLF:** `desktop/store.c` ve `desktop/wlf.c` paket doğrulama ve seçim noktalarıdır. `asi_wlf_t` → `main_kernel/wlf_user.c` → Ring-3 `int 0x80` → `kernel_plus/system/wolf_bridge.c`. `wolf_api_t` çağrıları ve GUI olayları broker üzerinden geçer. Bu yol `sdk/build.sh` ve libWolf içindir.
- **ELF64 ve WLF içindeki ELF:** [WLF başlığındaki](../../include/arctian/wlf.h) `WLF_FLAG_RING3_ELF` dalı `spawn_elf_path` kullanır. `posix_proc.c` → `posix_elf.c` (gerektiğinde AFS'ten `PT_INTERP`) → `syscall_entry.S` ve `posix_syscall.c` → VM, FD, socket, süreç/sinyal ve grafik işlemleri. `sdk/toolchain/` musl tabanlı araçları, `sdk/userland/` uygulama ve paketleme betiklerini içerir. ABI uyumluluğu Linux çekirdeği kullanımı anlamına gelmez.
- **Yerel Wayland:** `sdk/firefox/firefox_launcher.c` arşiv açma, yorumlayıcı ve compositor başlangıcını yönetir. `sdk/wayland/arctian_wayland.c` içindeki `wl_shm` ve damage işlemleri → `arctian_gfx_*` → `kernel_plus/posix/posix_gfx.c` → `desktop/posix_win.c` → LVGL. Girdi ve pencere olayları ters yönde döner.
- **Güvenlik:** Paket imzası, AFS inode koruması, `kernel_plus/system/caps.c`, `av.c` içindeki Shield ve izin kapısı, `desktop/consent.c` ile uygulama içi sandbox farklı katmanlardır. Bir katmanın çalışması diğerlerini kanıtlamaz.

## Ayrı port: Linux kullanıcı alanı

`make linux-iso` → `scripts/build-iso.sh` → masaüstü `.deb` paketi ve `debian/` live-build. `packaging/arctian-desktop.service` kabuğu başlatır. `linux/desktop-host/asi_linux.c` Linux hizmetlerini ortak ASI'ye bağlar. SDL2 veya `kmsout.c` ve `evinput.c` kullanılır. `wayland_srv.c` libwayland-server ile süreç içinde çalışır; `wl_shell.c` yüzeyleri LVGL'ye bağlar ve Firefox ESR başlatıcısını içerir. Yerel `arctian-wayland.elf` değildir.

Ortak terminalin `spawn_capture_start/poll/cancel` alanları bu port için `asi_posix_t` sonuna eklenmiştir. Alan sırası ve opsiyonel callback kontrolleri iki hedefi de etkiler. [Migrasyon analizi](../migration/ANALIZ.md), [yol haritası](../migration/YOL-HARITASI.md) ve [APT notları](../migration/APT-ENTEGRESYON.md) port kapsamındadır.
