# Teknik durum — 12 Aralık 2026

İncelenen kaynak: `main` üzerindeki `28b0cab144e3aae8982d9a3fd2a27c1ea9703118`. Tam geçmişte bu revizyona ulaşan 245 commit var. [Sürüm kaynağı](../../version.json) ve [CHANGELOG](../../CHANGELOG.md) **1.4.1**. [README](../../README.md) **1.4** tanıtımıdır; son değişikliği `81b65d3`. Depodan derlenen imaj ile yayımlanmış bir ISO aynı kabul edilmedi.

## Geçmişin bugüne etkisi

- `db054de` (0.7) WLF modelinden `b6dd76b` (1.0) hibrit imaja; `e7865c1` (1.1) AFS v7 ve kurulumdan `7746f16` (1.2) SMP/sürücü değişikliklerine uzanan yerel hat var. [1.1 durum defteri](../1.0-durum.md) ve [0.7 hata arşivi](../bilinen-hatalar.md) tarihsel kayıtlardır.
- `84527a5` (1.3) ELF64 WLF ve Shield, `a77cf29` (1.4) dinamik ELF/Wayland, `9786e43` (1.4.1) AFS, ağ, ses, sinyal ve grafik değişikliklerini getirdi. [Mimari kılavuzun](../mimari.md) son değişikliği 1.1; WLF anlatımı sonraki ELF dalını kapsamıyor.
- `git diff --stat 9786e43..28b0cab`: 8 commit, 70 dosya. `bf69644` Debian live-build, `c39075b` ve `3b17338` host/DRM, `f227ccf`–`815a883` Wayland protokolleri, `4e84fe1` mağaza görünen adı, `28b0cab` Süper+F. Bu aralıkta `boot/`, `main_kernel/`, `kernel_plus/`, `install/`, `lib/`, `sdk/` değişmedi. Ortak masaüstü, ASI, recovery başlığı ve Makefile değişti. `make` hâlâ bağımsız hedefi seçer.

## İzleyen çalışma: temiz yerel derleme

Üst düzey [Makefile](../../Makefile), yerel C derlemesine `include/freestanding` arama yolunu ekler. [`string.h`](../../include/freestanding/string.h) ve [`stdio.h`](../../include/freestanding/stdio.h), Arctian'ın zaten sağladığı işlevleri bildirir. Derleyici ve mbedTLS böylece bu iki başlık için host glibc'nin `__*_chk` sarmalayıcılarına bağlanmaz. Derleme dizini anahtarı yeni arama yolunu içerir; eski nesneler yeniden kullanılmaz. Linux host Makefile'ı, SDK, çalışma zamanı, ABI, testler ve CI değişmedi.

- Ubuntu 24.04 / GCC 13.3.0: temiz `make -j4 efi && make -j4 pack` özel bayrak olmadan geçti. ISO 60.180.480 bayt. `xorriso` BIOS ve UEFI girdilerini gösterdi. CI hesabında Slot B 53.432. sektörde bitiyor; 12.104 sektör boş. Bu, OTA geri dönüş testi değil.
- Bu ISO, QEMU'da BIOS/i440FX ve UEFI/Q35 (OVMF pflash) ile `[inst] picker ready` noktasına ulaştı. `make test-uefi </dev/null` geçti; seri logda `ebs=OK`, `[mk] start` ve erken VMM öz-testleri görüldü. Hedef disk eklenmedi; kurulum ve yeniden açılış bu testin parçası değildi.
- `nm -u` dört yerel ELF'te çözümlenmemiş sembol, mbedTLS arşivinde ise glibc `__*_chk` referansı bulmadı. İlk incelemedeki teşhis imajıyla karşılaştırıldığında dört ELF'in global sembol adları ve türleri değişmedi. Linux host derleme komutlarına yeni başlık yolu girmedi; host GCC'nin fortification seviyesi değişmedi.
- Ek teşhis bayrağı olmadan `make test-smp </dev/null` yine beklenen debug satırı olmadığı için kaldı; `AP online=3/3`, LAPIC tick'leri, ilerleyen sayaçlar ve masaüstüne geçiş işareti görüldü. İzolasyon imajı Ring-3 WLF öz-testini geçti, sonra bilinen `panic: Debug` durumunu yeniden gösterdi. Bunlar bu derleme düzeltmesinin kapsamı dışında kalan ayrı kabul sorunlarıdır.
- Terminalde `memcpy` ve `memmove` için önceden var olan bildirim uyarıları sürüyor. Bu çalışmanın kapsamı varsayılan yerel derlemenin bağlama hatası.

## İlk incelemedeki doğrulama

Ubuntu 24.04 x86-64, GCC 13.3.0, binutils 2.42, QEMU 8.2.2. Derlemeler kaynak revizyonunun ayrı `git archive` kopyalarında yapıldı. Host araçları CI listesinden, `sfdisk` için ayrıca `fdisk` paketinden sağlandı. Aşağıdakiler yerel sonuçlardır; GitHub Actions sonucu değildir.

| Durum | Deney ve kanıt | Sınır |
|---|---|---|
| Geçti | `CC="ccache gcc" make -j4 efi` → `build/uefi/BOOTX64.EFI`. `main_kernel` ve `desktop` ayrı hedefleri de bağlandı. | Tüm sistemin derlendiği anlamına gelmez. |
| Başarısız | Aynı ortamda `make -j4 pack`: `Makefile:436` içinde `kernel_plus.elf` bağlanırken `__memcpy_chk`, `__memset_chk`, `__snprintf_chk` vb. çözümlenemedi. | ISO oluşmadan durdu. |
| Kontrollü deney geçti | Temiz ayrı kopyada `CC="ccache gcc" EXTRA_CFLAGS=-U_FORTIFY_SOURCE ARCTIAN_REQUIRE_UEFI=1 make -j4 pack` → IMG ve 60.184.576 baytlık ISO. `xorriso` iki El Torito girdisi (BIOS, UEFI) gördü. CI hesabıyla Slot B sonu 53.440, kalan 12.096 sektör. | Bu bayrak yalnızca teşhis içindi. Varsayılan derleme düzelmedi. Slot alanı OTA testi değildir. |
| Tekrarda geçti | İlk `make test-uefi` boş seri logla kaldı. `make test-uefi </dev/null` aynı tek dosyalı OVMF ile geçti. Ham logda `ARCTIAN-UEFI-OK`, `ebs=OK` ve `[mk] start` var. | Test yalnız ilk işareti zorunlu tutuyor; [loader.c](../../boot/uefi/loader.c) onu `uefi_boot_kernel()` öncesi basıyor. |
| Kurulum ekranına ulaştı | Kontrol ISO'su BIOS (`-machine pc`) ve UEFI (Q35, OVMF CODE/VARS pflash) ile `[inst] picker ready` noktasına ulaştı. UEFI test ESP'siyle de ELF yükleme, `ExitBootServices`, çekirdek başlangıcı ve iki VMM `OK` işareti görüldü. | BIOS/Q35 kısa denemesi `[mk] media init` noktasında kaldı; uzatılmış deneme iptal edildi. ISO'da hedef disk yoktu; kurulum, yeniden başlatma ve Dual-Boot denenmedi. |
| SMP betiği kaldı; teşhis imajında AP görevleri doğrulandı | `EXTRA_CFLAGS=-U_FORTIFY_SOURCE make test-smp </dev/null`: `AP online=3/3`, üç AP'de LAPIC tick ve ilerleyen sayaçlar; istenen `gorev devraldi` satırı yok. Ayrı `pack SELFTEST=1` derlemesine `-DARCTIAN_SCHED_DEBUG` eklenince QEMU'da `cpu1: izleyici`, `cpu2: sayac1`, `cpu3: sayac2` görev devralmaları ve masaüstüne geçiş kaydedildi. | Betik yalnız `SELFTEST=1` ekliyor; [sched.c](../../kernel_plus/system/sched.c) bu satırı sadece `ARCTIAN_SCHED_DEBUG` ile basıyor. Bayraklı ölçüm varsayılan betiğin geçtiği anlamına gelmez. |
| WLF betiği geçti; konuk daha sonra panik verdi | `EXTRA_CFLAGS=-U_FORTIFY_SOURCE make test-isolation </dev/null`: `izole wlf ring3 ok`, `izolasyon selftest GECTI` ve sıfır çıkış kodu görüldü. Sonraki senkronizasyon öz-testinde `panic: Debug`; masaüstüne geçiş işareti yok. | [Betik](../../tests/isolation/run.sh) masaüstü işaretinin yokluğunu yalnız uyarı sayıyor. Paniğin kök nedeni belirlenmedi. WLF duman testi tam açılış veya kapsamlı izolasyon denetimi değildir. |
| Yalnız derlendi | `sh sdk/build.sh --check` geçti. `bash sdk/toolchain/build-toolchain.sh` ile ayrı sysroot, ardından `bash sdk/toolchain/arctian-cc` ve `bash sdk/toolchain/arctian-cxx` ile `tests/posix/exec_helper.c` ve `test_suite.cpp` `-O2` kullanılarak static PIE ELF64 üretildi. | Konuk içinde çalıştırılmadı. `f85ffb0` mesajındaki 23/23 bugünün sonucu değil. Sarmalayıcıların Git modu `100644`; [kılavuzdaki](../derleme.md) doğrudan çağrı yerine burada Bash kullanıldı. |
| Portta ilk kare doğrulandı | `make -j4 -C linux/desktop-host` → `arctian-desktop` ve `wltoy`. Varsayılan `shot` hedefi gözlemde 300 kareye ulaşmadı ve durduruldu. Ayrı `arctian-desktop --headless --shot … --shot-after 2` koşusu, özel bir `XDG_RUNTIME_DIR` ile Wayland soketini başlattı ve 1280×720 BMP üretti; duvar kâğıdı, simgeler ve dock görüldü. | SDL2 headless kontrolü. Wayland istemcisi, klavye girdisi, DRM, systemd ve Debian ISO denenmedi. |
| Başarısız | `make test-net` → `tests/net/run.sh yok (S4)`. | Ağ davranışını ölçmeden duruyor. `NET_TEST=1` ayrı bir açılış seçeneği. |

### Derleme hatasının ayrıştırılması

`Makefile` freestanding, `-nostdlib` ve `-O2` kullanıyor. Bu Ubuntu GCC'siyle `gcc -ffreestanding -nostdlib -O2 -dM -E -include string.h - </dev/null` çıktısı `_FORTIFY_SOURCE 3` ve `__USE_FORTIFY_LEVEL 3`. Örneğin `ath9k.c` host `<string.h>` başlığını alıyor; `nm -u` ile `ath9k.o` içinde `__memcpy_chk` ve `__memset_chk` görüldü. Kontrolde aynı nesne normal `memcpy` ve `memset` istiyor ve link tamamlanıyor. Sorun bu ortamda host başlıklarıyla freestanding çalışma zamanının uyuşmaması; paketleyici çalışmadan ortaya çıkıyor. Güvenlik kontrollerini genel olarak kapatmak veya sahte semboller eklemek bir çözüm kararı değildir.

## Kaynakta bulunanlar ve açık sınırlar

| Alan | Kaynak karşılaştırması | Doğrulanmayan veya eksik kısım |
|---|---|---|
| Bellek, süreç ve POSIX | `vmm_space.c` ayrı PML4, `posix_elf.c` `PT_INTERP` ve RO önbellek, `posix_proc.c` süreç ve sinyal yollarını içeriyor. `posix_syscall.c` içinde `NR_set_robust_list` ve `NR_rseq` yalnız `0` döndürüyor. | Tam POSIX uyumu denemez. `NR_uname` sabit `1.0.0` ve `Arctian OS 1.0` döndürüyor; ABI sürümü ile ürün sürümü ayrımı netleştirilmeli. |
| AFS ve blok | `lib/afs.h` v7 için 65.536 dosya üst sınırı tanımlıyor. `lib/afs.c` içinde 128 yazma veya 80 kirli sektör eşiği, dizin değişikliği, journal ve ön ayırma var. `AFS_DEFER_SECS` bir zaman ölçüsü değil. `posix_sys_fsync` AFS flush hatasını `-EIO` yapıyor. | Kapasite, elektrik kesintisi, yeniden bağlama ve veri bütünlüğü sınanmadı. Kapanışta flush çağrısı tek başına kalıcılık kanıtı değil. |
| Ağ, sürücüler, ses | README'deki 128 KB TCP yerine `tcp.h` 512 KiB RX ve 256 KiB TX tanımlıyor. `virtio_net.c` batch 64; `audio.h` 8 slot; `blk_ahci.c` 256 PRDT (eski mimari tablosu 64). | Bunlar yapılandırma değerleri. Hız, eşzamanlı ses, Wi-Fi, USB ve fiziksel GPU desteği ölçülmedi. NVIDIA framebuffer aktarımı donanımsal 3B hızlandırma kanıtı değil. |
| Masaüstü, SDK ve paketler | `tools/gen_apps.py` 15 gömülü uygulama kaydetti. `tools/arctianpack.py` WLF dosyalarını yalnız mevcutsa ekliyor. Kontrol ISO'sunun kökünde `.wlf` yoktu; `GL_CUBE.WLF` da yoktu. | Gömülü uygulama, kurulabilir WLF ve yayımlanmış paket sayıları ayrı. CHANGELOG'daki GL demosu ve README'deki Office/ELF paketleri temiz `pack` ile otomatik oluşmuyor. LVGL FPS ölçülmedi. |
| Yerel Wayland ve Firefox | `sdk/wayland/arctian_wayland.c` hasar alanlarını, `desktop/posix_win.c` sekiz kirli dikdörtgeni destekliyor. `sdk/firefox/firefox_launcher.c` açma ve başlatma kodunu içeriyor. | Katalog, Firefox 161.0.1 paket içeriği, açılış ve sayfa yükleme denenmedi. `terminal_r3.c` ve DuckStore varsayılan katalogları `withermen/Arctian-OS` adresini kullanıyor; yayın sahipliği ayrıca doğrulanmalı. |
| Güvenlik | WLF doğrulaması, izinler, Shield ve OTA manifesto kontrolü kaynakta var. `sdk/firefox/firefox_launcher.c` içerik, GMP ve RDD sandbox'larını kapatan ortam ayarları yapıyor. | Ring-3, tarayıcının kendi sandbox'ı değildir. Ret yolları, imza zinciri, karantina ve A/B geri dönüşü uçtan uca sınanmadı. |
| Debian portu | Yol haritasında açık görünen DRM/evdev, systemd ve süreç içi Wayland için kaynak var. Süper+F → `firefox-esr`; `scripts/test-launcher.py` süreç sayısını kontrol ediyor. | ISO ve Firefox ESR çalıştırılmadı. `asi_linux.c` klasik WLF başlatmayı `-1` ile reddediyor. Terminaldeki host komut desteği Store'da APT arka ucu değildir. Porttaki ESR testi yerel Firefox kanıtı değildir. |

## Yayın ve belge tutarsızlıkları

`git show --name-status eb17b17` ile `tools/build_office.sh`, `tools/make_update.py` ve `tools/sig_keygen.py` silinmiş. Daha sonra `7746f16` ile eklenen [release workflow](../../.github/workflows/release.yml) ilk ikisini çağırıyor; temiz depoda bu adımların girdileri yok. Yayın tetiklenmedi. [CI](../../.github/workflows/ci.yml) bağlantı kontrolü yerelde aynı sekiz belge üzerinde çalıştırıldığında tek kırık hedef `README.md → tools/sig_keygen.py` idi. CI glob'u `docs/ai/` veya `docs/migration/` altına inmiyor.

[İmza kaynağı](../../desktop/sig.c), `ARCTIAN_07_TEST` altında depoya kayıtlı özel test imzalama malzemesini kullanıyor. Aynı kaynak WLF paketleri ve OTA manifestoları için doğrulama yapıyor. Yayında hangi güven kökünün kullanıldığı ve test ile yayın anahtarlarının ayrıldığı teyit edilmedi. Dağıtımdan önce güven köklerini doğrula; yayın anahtarı etkileniyorsa yenileme ve geçiş planı gerekir. İmza üretilmedi; anahtar değerleri bu belgelere alınmadı.

İzlenecek işler ve kabul ölçütleri: [TASKS.md](TASKS.md).
