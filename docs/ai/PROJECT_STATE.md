# Arctian OS 1.4.1 | Teknik durum raporu

**İnceleme:** 12 Aralık 2026 · [Mustafa-Kayra/Arctian-OS, main, 28b0cab](https://github.com/Mustafa-Kayra/Arctian-OS/commit/28b0cab144e3aae8982d9a3fd2a27c1ea9703118) · `28b0cab144e3aae8982d9a3fd2a27c1ea9703118`

**Sonuç:** Bağımsız x86_64 çekirdek, Linux olmadan masaüstüne ulaşabiliyor. GCC 13.3 ile üretilen normal ISO, BIOS ve UEFI altında grafiksel kurulumun disk seçicisine; `DEBUG=1` ISO ise her ikisinde de 1280×720 LVGL masaüstüne ulaştı. **Bu sonuç sürümün dağıtıma hazır olduğunu göstermiyor.** GCC 14.2 paketlemeyi durduruyor. Bazı test yapılandırmalarında açılış sırasında panik görüldü. Temiz ISO, README’deki kapsamlı uygulama paketiyle eşdeğer değil.

**Öncelik:** Önce terminalin ortak derleme hatasını ve testlerin yanlış olumlu/olumsuz sonuç üretme riskini çöz. Sonra BIOS öz-testlerindeki paniği normal masaüstü açılışından ayır. Uygulama ve donanım kapsamını bundan sonra genişlet. Bu incelemede onarım yapılmadı.

## Dayanak ve yöntem

- Uzak `main` ile yerel HEAD karşılaştırıldı. Başlangıç çalışma ağacı temizdi. HEAD’den erişilen 245 commit ve 2.617 izlenen dosya vardı. Tam Git nesneleri getirildikten sonra `git fsck --connectivity-only --no-reflogs` başarılı; HEAD altında eksik nesne yok.
- [README](../../README.md), [CHANGELOG](../../CHANGELOG.md), [version.json](../../version.json), `docs/` içindeki kılavuzlar ve migrasyon planı, derleme grafiği, CI/release iş akışları ve kritik kaynak yolları karşılaştırıldı. Git geçmişi sürüm dönüm noktaları ve son sekiz commit üzerinden incelendi. Her işlev satır satır doğrulanmadı.
- Linux x86_64 derleme ortamı: Debian GCC 14.2.0 ve ayrı temiz kaynak ağacında GCC 13.3.0, Make 4.4.1, binutils 2.44, NASM 2.16.03. Derleyici hatalarını bastıran bayrak kullanılmadı. Aynı `HEAD` için farklı nesne ağaçları kullanıldı.
- QEMU 10.0.13, TCG, 4 vCPU, 1 GiB RAM, ağ kapalı; BIOS için SeaBIOS, UEFI için OVMF 4M ve geçici değişken kopyası. Sanal CD testlerinde hedef disk bağlanmadı, ham imajlarda geçici yazma katmanı kullanıldı. Önyükleme kanıtı seri günlük ve belirtilen durumlarda ekran görüntüsüdür. Süre sınırlı QEMU’nun durdurulması konuk sistemin başarıyla kapandığı anlamına gelmez.

## 1. Hangi kod çalışıyor?

Kök [Makefile](../../Makefile) varsayılan olarak bağımsız hedefi bağlar. `make linux-iso` ayrı bir Debian canlı sistemidir. Bunları birleştiren ortak alanlar `desktop/`, ASI ve uygulama kayıt üreticisidir. Yeni Linux portunun varlığı eski çekirdeğin kaldırıldığı anlamına gelmez. Ayrıntılar ve dosya ilişkileri: [ARCHITECTURE](ARCHITECTURE.md).

| Git kesiti | Ne değişti? | Bugüne etkisi |
|---|---|---|
| `db054de` → `3372431` → `9851020` | 0.7 WLF tabanı, SMP hazır kuyrukları ve LAPIC, ardından izole native WLF yürütücüsü. | Native WLF yolu POSIX ELF yolundan eskidir; iki test birbirini kapsamaz. |
| `b6dd76b` → `e7865c1` → `7746f16` | 1.0 hibrit ISO, 1.1 AFS v7 ve UEFI/dual-boot, 1.2 SMP ve aygıt çalışmaları. | `docs/1.0-durum.md` 1.1’in kaydıdır, bugünkü onay listesi değildir. |
| `84527a5` → `a77cf29` → `9786e43` | 1.3 Ring-3 ELF taşıyan WLF ve Shield; 1.4 dinamik ELF ve Wayland; 1.4.1 AFS, ağ, ses, sinyal, arayüz ve GL değişiklikleri. | Son bağımsız sürüm başlığı 1.4.1; sonraki değişiklikler ortak kodu da etkiliyor. |
| `bf69644`, `c39075b`, `3b17338` | Debian live-build, Linux ASI + SDL2, sonra DRM/evdev. | `c39075b` ortak terminale de dokundu; iki GCC tanısının satırları bu committen geliyor. |
| `f227ccf`, `0541957`, `815a883` | Linux masaüstünde süreç içi Wayland, veri aygıtı ve alt yüzey desteği. | Bu değişiklikler `sdk/wayland/` içindeki bağımsız sunucuya ait değil. |
| `4e84fe1`, `28b0cab` | Mağazanın görünen adı ve Linux oturumundaki Süper+F başlatıcısı. | `firefox-esr` başlatma kodu, bağımsız sistemde `firefox.wlf` çalıştığının kanıtı değil. |

[`9786e43..28b0cab` farkı](https://github.com/Mustafa-Kayra/Arctian-OS/compare/9786e43...28b0cab): 70 dosya. `boot/`, `main_kernel/`, `kernel_plus/`, `install/`, `lib/`, `sdk/` doğrudan değişmedi. Buna karşılık altı `desktop/` dosyası, `include/arctian/{asi,recover}.h`, Makefile ve uygulama üreticisi ortak derlemeyi etkiliyor.

## 2. Derleme ve test sonuçları

**Durum dili:** “Doğrulandı” yalnızca yazılı kabul ölçütü içindir. “Kısmi” kanıtın zincirin bir kısmını kapsadığını, “hata” beklenen sonuca ulaşılamadığını, “engelli” ortam veya girdi eksiğini, “doğrulanmadı” deney yapılmadığını belirtir.

| Deneme | Sonuç | Ölçüm ve sınır |
|---|---|---|
| GCC 14.2, `make -j4 boot main_kernel install kernel_plus efi` | **Doğrulandı** | Çıkış 0. NASM yükleyicileri, çekirdekler, kurulum modülü ve PE/COFF EFI üretildi. Masaüstü bu komutta yok. |
| GCC 14.2, `make -j4 pack` | **Hata** | Çıkış 2. [Terminal](../../desktop/apps/terminal/main.c) satır 70 `memmove`, 3383 `memcpy`: örtük fonksiyon bildirimi. `lib/crt.c` tanımları var, bu çeviri biriminde uygun bildirimler görünmüyor. Hata bağlama aşamasından önce. |
| GCC 13.3, `make -j6 pack` | **Doğrulandı, uyarılı** | Derleyici aynı iki tanıyı uyarı olarak verdi. 60.217.344 bayt ISO, 256 MiB IMG. `xorriso -report_el_torito plain`: BIOS ve UEFI girdileri var. 15 gömülü uygulama kaydı üretildi. |
| GCC 13.3, CI’daki Slot B boyut hesabı | **Doğrulandı** | `32832 + 5556 + 15004 = 53392`. AFS’den önce 12.144 sektör boş. Yalnızca boyut hesabı; OTA uygulanmadı. |
| Normal ISO, BIOS `pc` ve UEFI `q35` | **Doğrulandı** | Her ikisinde `[inst] picker ready`, `disks=0`. Kurulum, dual-boot ve diske yeniden açılış denenmedi. |
| GCC 13.3, `make -j6 pack DEBUG=1` | **Doğrulandı** | BIOS `pc` ve UEFI `q35`, `-cpu max`. İki konukta `AP online=3/3`, masaüstüne geçiş ve 23. saniyede alınan ekranlarda dosya yöneticisi/çöp kutusu simgeleri ve dock görüldü. Etkileşim ve FPS ölçülmedi. |
| BIOS `q35` + CD | **Kısmi / açık** | Normal ISO’da 18 sn, aşağıdaki öz-test ISO’sunda 42 sn sonunda son kayıt `[mk] media init`. `pc` ile aynı sonuca ulaşmadı. Kalıcı kilitlenme kanıtlanmadı. |
| GCC 13.3, `make test-isolation` | **Doğrulandı** | Çıkış 0. Ham imajda örnek Ring-3 yazısı, çıkış 0, masaüstüne geçiş; AFS izin ve `multiuser11` işaretleri de OK. Bu küçük native WLF örneği tam uygulama veya bütün güvenlik sınırlarının testi değil. |
| GCC 13.3, `make test-smp` | **Test hatası** | Çıkış 2. `AP online=3/3`, sayaçlar ilerliyor. Beklenen `gorev devraldi` kaydı yok. Aşağıdaki kontrol, test ile derleme bayrakları arasındaki uyuşmazlığı gösterdi. |
| GCC 14.2, `make test-uefi` | **Ortam engeli** | Çıkış 2. Betik OVMF’yi sabit sistem yollarında arıyor. Yerel OVMF ile yukarıdaki ayrı ISO denemeleri yapıldı; bu hedef geçmiş sayılmadı. |
| `make test-net` | **Hata** | Çıkış 2; `tests/net/run.sh` depoda bulunmuyor. Dahili ağ öz-testleri bunun yerine sayılmadı. |
| SDK `sayac`, `sh sdk/build.sh` | **Kısmi** | Örnek kopyasında derleme başarılı. Linker ara ELF’te RWX segmenti bildirdi. Anahtarsız çıktı 5.923 bayt ve imzasız. Bu sonuç kurulum/çalıştırma başarısı değil. |
| SDK Wayland ve Linux host | **Engelli** | `bash sdk/wayland/build_wayland.sh` çıkış 126: `sdk/toolchain/arctian-cc` Git modu `100644`. Ayrı host protokol istemcisi ve sunucusu derlendi; yerel Unix soketi ortamda reddedildi. `make -C linux/desktop-host -j2 all`, `xdg-shell.xml` eksikliğinde durdu. Portun canlı ISO’su derlenmedi. |

### Birbiriyle karıştırılmaması gereken üç bulgu

**SMP testi ve scheduler.** [Test](../../tests/smp/run.sh) `SELFTEST=1` ile paketliyor, ardından `[sched] cpuN gorev devraldi` bekliyor. [`sched.c`](../../kernel_plus/system/sched.c) satır 1102–1105 bu satırı yalnız `ARCTIAN_SCHED_DEBUG` tanımlandığında derliyor. Kök Makefile `SELFTEST=1` için bu tanımı vermiyor. Ayrı `make -j6 pack SELFTEST=1 EXTRA_CFLAGS=-DARCTIAN_SCHED_DEBUG` ve aynı ham imaj deneme düzeninde `cpu2 gorev devraldi: sayac1` görüldü. Bu, eksik gözlem sinyalini açıklar; tüm SMP davranışlarının doğru olduğunu kanıtlamaz. Orijinal test sonucu hâlâ başarısız.

**Öz-testli debug ve normal debug.** `make -j6 pack DEBUG=1 SELFTEST=1 WFL_SELFTEST=1` ile ayrı imaj üretildi. BIOS `pc`, `-cpu max` ile hem sanal CD hem geçici ham disk çalıştırmasında `[wlf] izolasyon selftest GECTI` sonrasında `[FTL] panic: Debug` gözlendi. Aynı donanım profilindeki öz-testsiz debug ISO masaüstüne ulaştı. Standart `test-isolation` ise farklı bayrak ve CPU ayarlarıyla geçti. Sıralama nedensellik değildir; WLF, scheduler veya BIOS kök neden ilan edilmedi. [İzolasyon betiği](../../tests/isolation/run.sh) masaüstü satırı yoksa yalnızca uyarıyor. Olumlu işaretlerden sonraki hata günlükleri ayrıca değerlendirilmelidir.

**AFS ve canlı medya.** UEFI `q35` öz-test ISO’sunda `afs_perm_selftest` yazılamayan ortam nedeniyle atlandı. `caps_multiuser_selftest` ise `a_rw=FAIL` ve `shared=FAIL` bildirdi; kabuk çağrısına kadar devam edildi. Aynı çok kullanıcılı test iki standart ham imaj koşusunda geçti. [`kernel_plus/init.c`](../../kernel_plus/init.c) ve [`caps.c`](../../kernel_plus/system/caps.c) iki testte farklı önkoşul denetimleri kullanıyor. Bu fark bir dosya izin hatasını ne kanıtlar ne dışlar. Günlük kurtarma ve kalıcı veri bütünlüğü ayrıca doğrulanmalı.

## 3. Belgeler ile çalışan kaynak arasındaki farklar

| İddia / beklenti | Kaynaktaki karşılığı | Değerlendirme |
|---|---|---|
| README 1.4, durum defteri 1.1, migrasyon hedefi 1.5-linux | `version.json` ile CHANGELOG 1.4.1. Kök Makefile buradan okuyor, Linux host Makefile değeri ayrıca `1.4.1` olarak yazıyor. | Bağımsız derleme için 1.4.1 kullan. Linux sürümünü otomatik eşzamanlı varsayma. |
| README’de 128 KB TCP; `docs/mimari.md` içinde 16 VMM CPU önbelleği | `kernel_plus/net/tcp.h` TX 256 KiB, RX 512 KiB; `main_kernel/paging.c` içinde `VMM_PCPU_MAX_CPUS=64`. | Belgeler geride; sabitler hız veya 64 çekirdek testi değildir. |
| Mimari kılavuzunda `SYSCALL/SYSRET` ve modül giriş ofseti | [`syscall_entry.S`](../../kernel_plus/posix/syscall_entry.S) `swapgs` ve `iretq` ile dönüyor. `main_kernel/main.c` ve `kernel_plus/init.c` modül girişinde `load_addr` kullanıyor. | Düşük düzey değişiklikte genel anlatımı değil fiilî giriş ve dönüş kodunu izle. |
| 1.4.1 notlarında GL demosu ve kapsamlı uygulama seti | `tools/arctianpack.py` mevcut WLF girdilerini koşullu kopyalıyor. Temiz normal ISO’nun kökünde hiç `.wlf` yoktu; `GL_CUBE.WLF`, Office, `FETCH.WLF` ve `TERMINAL.WLF` de yoktu. | Kaynak varlığı ile kurulu uygulamayı ayır. İndirilen resmî sürüm imajı incelenmedi. |
| `wf install firefox` | `sdk/userland/apps/terminal_r3.c`, `/apps/fetch.wlf` ve `withermen/Arctian-OS` deposundaki `apps-v1` kataloğunu kullanıyor. `sdk/firefox/firefox_launcher.c` ilk açılışta BusyBox ve paket içi çalışma ortamına ihtiyaç duyuyor. | Temiz ISO’dan uçtan uca Firefox 161.0.1 doğrulanmadı. `Süper+F` ile Linux Firefox ESR ayrı kanaldır. |
| SDK’da anahtarsız derleme sonrası doğrudan kurulum beklentisi | `wlfpack.py --inspect` checksum kontrol ediyor. Ayrı bir host kontrolünde gerçek `desktop/sig.c:sig_verify_pkg`, izlenen `pyrt`, `sayac`, `uidemo` için 0; yeni imzasız `sayac` için −1 verdi. `wlf_validate` imza istiyor. | Checksum ile imzayı ayır. İmzalı örneklerin tamamı çalıştırılmış sayılmaz. |
| Debian yol haritasında DRM ve Wayland halen açık | `kmsout.c`, `evinput.c`, `wayland_srv.c`, `wl_shell.c` ve systemd birimi var. `asi_linux.c:w_run_image` ve `w_run_image_body` ise −1 döndürüyor. | Port kısmen uygulanmış. Native libWolf köprüsü tamamlanmadı. APT terminal desteği, Store GUI’nin APT yönetimi anlamına gelmez. |
| CI / yayımlama zinciri | [CI](../../.github/workflows/ci.yml) bağlantı kontrolüyle aynı sekiz dosyada tek kırık yerel bağlantı: README → `tools/sig_keygen.py`. [Release](../../.github/workflows/release.yml) ağaçta olmayan `tools/build_office.sh` ve `tools/make_update.py` araçlarını çağırıyor. | Bunlar statik olarak saptanan engellerdir. GitHub Actions veya imzalı yayın çalıştırılmadı. |

## 4. Kalan doğrulama sınırı

- **Kısmen doğrulandı:** VMM’nin açılış koruma/muhasebe kontrolleri, dört sanal CPU’da AP başlangıcı, örnek native WLF, AFS temel izinleri, QEMU BGA ekranı ve LVGL masaüstünün ilk görüntüsü. Ölçülen grafik yolunda BGA etkin, ses tarafında PC speaker seçildi.
- **Kaynakta uygulama var, kapsamı açık:** `PT_INTERP`, sinyaller, `mmap`, ELF önbelleği, `fsync`, AFS v7 journal, sekiz ses yuvası, Shield/izin kapısı ve güncelleme doğrulaması. `posix_syscall.c` içinde desteklenmeyen çağrılar için `-ENOSYS`, `NR_rseq` ve `NR_set_robust_list` için yalnız başarı döndüren dallar var. Tam POSIX/Linux uyumluluğu iddia edilemez.
- **Doğrulanmadı:** Gerçek diske/dual-boot kurulum, güç kaybında AFS kurtarma, OTA güncelleme/geri dönüş, kapsamlı POSIX C++ paketi, Firefox ve Wayland etkileşimi, fiziksel GPU/Wi-Fi/xHCI/ses, gerçek ağ/TLS ve 60 FPS. Hiçbirine bu raporda başarı verilmedi.

## 5. Aynı denemeyi yeniden kurma

Kullanıcının üzerinde çalıştığı ağacı temizleme. Her derleyici için ayrı kopya kullan; GCC 13 örneğinde `CC` gerçekten o aracı göstermeli. Aynı isimli `build/arctian.iso` ve `.img` sonraki `pack` çalışmasında yenilenir. Her denemeden önce veya hemen sonra ilgili imajı ayrı adla sakla.

```sh
git status --short --branch
git rev-parse HEAD
git log -8 --oneline
gcc --version
make -j4 boot main_kernel install kernel_plus efi
make -j4 pack
```

GCC 13.3 kullanılan ayrı temiz ağaçta çalıştırılan komutların özeti:

```sh
export CC=gcc-13
make -j6 pack
xorriso -indev build/arctian.iso -report_el_torito plain -ls / --
make -j6 pack DEBUG=1
make -j6 pack DEBUG=1 SELFTEST=1 WFL_SELFTEST=1
make test-isolation
make test-smp
```

Son iki standart hedef ayrı çalışma dizinlerinde çalıştırıldı. QEMU başlatıcısına yalnız yerel ROM arama yolu, `-net none` ve `-snapshot` eklendi; test kodu ve kabul ölçütleri değişmedi. Tanısal özel ISO koşularında `-machine pc` veya `-machine q35`, `-accel tcg -cpu max -smp 4 -m 1024M -net none -no-reboot` ve seri kayıt kullanıldı. UEFI’de salt okunur OVMF CODE ile geçici VARS eşlendi. İmaj özetleri tarih, araç zinciri ve paket girdilerine bağlıdır; yeniden üretimde aynı hash zorunlu bir kabul koşulu değildir.

| Bu koşudaki ISO | SHA-256 |
|---|---|
| Normal | `52842b82011fe7cc1b445bb8b5878c5a17e3e6ba3c9f9df414bad106bed2327e` |
| `DEBUG=1` | `c32b78deebfa86486cf65c7855abec97453ef7f2f5020f18a9af963d24eea4e0` |
| `DEBUG=1 SELFTEST=1 WFL_SELFTEST=1` | `d4fd68392bbbdae7b889e35f1de038e6cda30a558fcf763bca850435d756e7c0` |

[Öncelikler ve kabul ölçütleri](TASKS.md) · [Kararlar](DECISIONS.md) · [Oturumu devral](HANDOFF.md)
