# Arctian OS görev listesi

**13 Aralık 2026 · `b9e4124` ve çift ISO yayın değişikliği.** Aşağıdaki bekleyen işler, [teknik rapordan](PROJECT_STATE.md) çıkarılan önerilerdir; kod değiştirme yetkisi değildir.

## Tamamlandı

- [x] **I-01 · Proje envanteri.** Uzak HEAD, çalışma durumu ve geçmiş doğrulandı. Eski belgeler ile geçerli derleme hedefleri ve paylaşılan arayüzler karşılaştırıldı.
- [x] **I-02 · Bağımsız hedefin ilk doğrulaması.** GCC 14 ve 13 sonuçları ayrıldı. Normal ISO’da iki firmware yolu için disk seçici, debug ISO’da iki masaüstü görüntüsü doğrulandı.
- [x] **I-03 · Test ve SDK kontrolü.** SMP, izolasyon, UEFI, ağ, imza, paket içeriği ve Linux host engelleri ayrı raporlandı. Başarısız bir testin incelenmiş olması hatanın giderildiği anlamına gelmez.
- [x] **I-04 · Kalıcı bağlam.** Kök `AGENTS.md` ile `docs/ai/` altındaki beş dosya hazırlandı. Eski kılavuzlar korundu; Ubuntu ve Debian ölçümleri tek kümede uzlaştırıldı.
- [x] **D-01 · Sistem Tanılama (#12).** Ayarlar ekranı, ASI aygıt sabitleri ve yerel sağlayıcı `bff8966` tabanında. Açılış, CPU, RAM ve etkin grafik/ses bilgileri gözlendi.
- [x] **D-02 · Freestanding derleme (#10).** Host başlıklarından gelen bağlama hatası giderildi; Ubuntu 24.04’te özel bayrak olmadan kurulum seçicisine ulaşıldı. Birleşik kaynak Debian GCC 13.3 ile ayrıca derlendi ve BIOS/UEFI altında sınandı.
- [x] **D-03 · Debug önizlemesi.** Temiz `make debug` çıktısı ve ZIP içeriği doğrulandı. Ayrı yayın işinde iki ISO, iki firmware, sağlama toplamları ve başarısızlık koşulları yerelde sınandı.

## Yayın doğrulaması bekleniyor

- [ ] **R-01 · İlk gerçek etiket.** Yetkili bir sürümde `version.json` ile eşleşen yeni `v*` etiketinin iş akışı güncellemesini içerdiğini doğrula. Normal ISO, debug ISO, SHA-256 listesi ve eksik paket açıklamalarını karşılaştır. Yarım taslakta otomatik değiştirme yapma. Deneme için etiket veya sürüm oluşturma.

## Ayrı teslim edilen, bu ağaçta bulunmayan çalışma

GCC 14 için terminal bildirim düzeltmesi ve `make test-boot` yerel yaması hazırlanıp sınandı. Bu yama #9–11’in parçası değildir. Yeni tabana uyarlama ve tekrar doğrulama P0-1’dir.

## Bekleyen işler ve kabul koşulları

| Sıra | İş ve ilk bakılacak yer | Tamamlandı sayılması için |
|---|---|---|
| P0-1 | **GCC 14 ve açılış matrisi.** Ayrı teslim edilen yamayı `Makefile`, `include/freestanding/string.h` ve `desktop/apps/terminal/main.c:70,3383` ile uzlaştır. | Temiz GCC 13 ve 14 derlemelerinde iki örtük bildirim tanısı yok; bastırma bayrağı kullanılmıyor. Paketleme ve El Torito girdileri doğrulanmış. BIOS ve UEFI’de normal ISO seçiciye, debug ISO ilk kareye ulaşmış; sonraki panik başarı sayılmıyor. Linux host bağımlılıkları sağlandığında ortak terminal de yeniden derlenmiş. |
| P0-2 | **Öz-testli açılış paniği.** `DEBUG`, `SELFTEST`, `WFL_SELFTEST` ayarlarını ve CPU profilini ayrı değişkenler olarak karşılaştır. Kapsam: `kernel_plus/init.c`, `main_kernel/wlf_user.c`, scheduler ve ilgili testler. | İlk bozulan aşama ve kök neden kanıtlı. Normal ve öz-testli açılışlar tekrarlı koşularda beklenen son duruma ulaşıyor; sonradan gelen panik test başarısı sayılmıyor. |
| P0-3 | **SMP kabul ölçütü.** `tests/smp/run.sh` ile `kernel_plus/system/sched.c:1102` arasındaki tanısal bayrak uyuşmazlığını çöz. | Stok `make test-smp` AP üzerinde gerçek görev yürütmeyi ve sayaç ilerlemesini doğruluyor. Sadece işlemcilerin çevrimiçi olmasıyla geçmiyor; üretim günlüğüne sürekli tanılama eklenmiyor. |
| P1-1 | **Derleme ve yayın girdileri.** `tests/net/run.sh`, `tools/build_office.sh`, `tools/make_update.py` ile README’deki `tools/sig_keygen.py` referanslarını doğru kaynak veya desteklenen eşdeğerleriyle karşılaştır. | Gerçek ağ testi çağrılabilir. Yerel bağlantılar temiz. Office ve OTA araçları zorunlu ISO yolundan ayrıldı; paket üretiminin kendisi ayrıca doğrulanmalı. Uygulama manifestosu ile ISO içeriği tutarlı. WLF/OTA yayın güven köklerinin test anahtarlarından ayrıldığı doğrulanmış. İmzalı yayın ve anahtar değişimi ayrıca onay gerektirir. |
| P1-2 | **AFS doğrulaması.** `lib/afs.c`, `kernel_plus/system/caps.c`, `install/installer.c` ve `lib/media.c`. Salt okunur medya ile yazılabilir imajı ayır. | Yazılamayan ortam nedeni açık; yazılabilir denemede izin, paylaşım, yeniden bağlama ve journal kurtarma sonuçları ayrı. Atılabilir diskte BIOS/UEFI kurulum, GPT/ESP koruması, kesintili commit ve A/B geri dönüşü öncesi/sonrası veri karşılaştırılmış. |
| P1-3 | **BIOS q35 CD yolu.** `lib/media.c:media_init`, `lib/atapi.c` ve `lib/iso9660.c`. | Aynı ISO, belirlenmiş denetleyici ve süreyle `pc`/`q35` farkı açıklanmış. Desteklenen yapılandırma seçiciye ulaşıyor; desteklenmeyen durum sessiz başarı sayılmıyor. |
| P1-4 | **SDK ve grafik uygulama zinciri.** `sdk/toolchain/arctian-cc` çalıştırılabilirliği, musl sysroot, Wayland protokol kontrolü, `fetch.wlf`, BusyBox, katalog ve imzalı paketler. | Host protokol testi ve bağımsız sistemde POSIX test paketi ayrı sonuçlarla kaydedilmiş. `uname`, `rseq`, robust list, klasik/ELF WLF ve imza/izin retleri ayrı değerlendirilmiş. Firefox için katalog sahipliği, sandbox sınırları, kurulum, ilk pencere, girdi ve kapanış doğrulanmış. |
| P2-1 | **Tanılamayı genişletme önerisi.** #12’den ayrı: disk durumu, sürüm, son açılış ve isteğe bağlı rapor dışa aktarma. | Yalnız doğrulanabilen alanlar kullanılır. Özel veri korunur; tanılama disk onarımı yapmaz. |
| P2-2 | **Kapsamı genişlet.** Gerçek aygıt matrisi, OTA geri dönüşü, uzun SMP/AFS çalışması, kare süreleri, Linux portuna ait DRM/Wayland ve WLF uyumluluğu. | Her sonuçta hedef, cihaz/VM, sürüm, test, kanıt ve kalan sınır kayıtlı. Portta `scripts/test-*.py` ve `linux-test-*` ayrı değerlendirilir. Port planı için [mevcut yol haritasını](../migration/YOL-HARITASI.md) kullan. |

**Önerilen sıradaki geliştirme:** P0-1. Birleştirme izni diğer geliştirmeleri kapsamaz. Bitirilen veya iptal edilen işi sırada bırakma; durum ve devir kaydını aynı görevde güncelle.
