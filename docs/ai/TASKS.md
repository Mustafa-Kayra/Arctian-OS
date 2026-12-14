# Arctian OS görev listesi

**13 Aralık 2026 · `7105772` ve yerel Pond + tanılama + açılış önizlemesi.** Aşağıdaki bekleyen işler, [teknik rapordan](PROJECT_STATE.md) çıkarılan önerilerdir; kod değiştirme yetkisi değildir.

## Tamamlandı

- [x] **P0-1 · GCC 14 ve açılış matrisi (yerel).** GCC 13.3 ve 14.2 ile ayrı temiz derleme, [iki ISO ve iki firmware](../../tests/boot/README.md), ortak Terminal host nesnesi. [Kanıt sınırları](PROJECT_STATE.md).
- [x] **D-07 · Sistem Tanılama raporu.** İki kabuktan gerçek Belgeler çıktısı; salt CD'de hata, normal AFS'de yeniden açma ve [bayt kontrolü](../../tests/diagnostics/check_report.py).
- [x] **D-08 · Başlatıcı ve ilk kurulum.** Türkçe arama, odak ve tuş teslimi, tema önizlemeleri ve tek kenar tutamacı. Sihirbazı atlama ve bitirme iki ayrı normal imajda doğrulandı.

- [x] **D-06 · İki masaüstünde tipografi ve hizalama.** [Font karşılaştırması ve üretim yöntemi](TYPOGRAPHY.md), dört OFL ağırlığı, yerel bileşenler ve iki arayüzde 720p/1080p/1440p karşılaştırması. [Deneme kapsamı](PROJECT_STATE.md).

- [x] **D-04 · İkinci masaüstü düzeni.** [Pond](POND.md) ve Arctian arasında açık uygulamaları koruyan geçiş, kullanıcı tercihi, Minimap, yerel başlatıcı, paneller, kilit ve geç açılış. [Test sonuçları](PROJECT_STATE.md).

- [x] **I-01 · Proje envanteri.** Uzak HEAD, çalışma durumu ve geçmiş doğrulandı. Eski belgeler ile geçerli derleme hedefleri ve paylaşılan arayüzler karşılaştırıldı.
- [x] **I-02 · Bağımsız hedefin ilk doğrulaması.** GCC 14 ve 13 sonuçları ayrıldı. Normal ISO’da iki firmware yolu için disk seçici, debug ISO’da iki masaüstü görüntüsü doğrulandı.
- [x] **I-03 · Test ve SDK kontrolü.** SMP, izolasyon, UEFI, ağ, imza, paket içeriği ve Linux host engelleri ayrı raporlandı. Başarısız bir testin incelenmiş olması hatanın giderildiği anlamına gelmez.
- [x] **I-04 · Kalıcı bağlam.** Kök `AGENTS.md` ile `docs/ai/` altındaki beş dosya hazırlandı. Eski kılavuzlar korundu; Ubuntu ve Debian ölçümleri tek kümede uzlaştırıldı.
- [x] **D-01 · Sistem Tanılama (#12).** Ayarlar ekranı, ASI aygıt sabitleri ve yerel sağlayıcı `bff8966` tabanında. Açılış, CPU, RAM ve etkin grafik/ses bilgileri gözlendi.
- [x] **D-02 · Freestanding derleme (#10).** Host başlıklarından gelen bağlama hatası giderildi; Ubuntu 24.04’te özel bayrak olmadan kurulum seçicisine ulaşıldı. Birleşik kaynak Debian GCC 13.3 ile ayrıca derlendi ve BIOS/UEFI altında sınandı.
- [x] **D-03 · Debug önizlemesi.** Temiz `make debug` çıktısı ve ZIP içeriği doğrulandı. Ayrı yayın işinde iki ISO, iki firmware, sağlama toplamları ve başarısızlık koşulları yerelde sınandı.

## Yayın doğrulaması bekleniyor

- [ ] **R-01 · İlk gerçek etiket.** Yetkili bir sürümde `version.json` ile eşleşen yeni `v*` etiketinin iş akışı güncellemesini içerdiğini doğrula. Normal ISO, debug ISO, SHA-256 listesi ve eksik paket açıklamalarını karşılaştır. Yarım taslakta otomatik değiştirme yapma. Deneme için etiket veya sürüm oluşturma.

- [ ] **R-02 · İlk gerçek PR.** Onaylı bir PR açıldığında [denetimde](../../.github/workflows/boot.yml) 4/4 ve yedi günlük seri günlük/PNG artefaktlarını teyit et. Yerel sonuç Actions çalışması değildir.

## Bekleyen işler ve kabul koşulları

- [ ] **D-05 · Pond kapsamını genişlet.** 720p'de daraltma/açma ve taşıma, 1080p ve 1440p'de başlatıcı kontrol edildi. Kalan: 1024×768, artırılmış metin ölçeği, dört dolu çalışma alanı, çok uzun harici uygulama adları ve tekrarlı geçişlerde kare süresi/bellek profili. Ayrı fiziksel donanım, düşük bellek ve gerçek yükseltme testleri açık.

| Sıra | İş ve ilk bakılacak yer | Tamamlandı sayılması için |
|---|---|---|
| P0-2 | **Öz-testli açılış paniği.** `DEBUG`, `SELFTEST`, `WFL_SELFTEST` ayarlarını ve CPU profilini ayrı değişkenler olarak karşılaştır. Kapsam: `kernel_plus/init.c`, `main_kernel/wlf_user.c`, scheduler ve ilgili testler. | İlk bozulan aşama ve kök neden kanıtlı. Normal ve öz-testli açılışlar tekrarlı koşularda beklenen son duruma ulaşıyor; sonradan gelen panik test başarısı sayılmıyor. |
| P0-3 | **SMP kabul ölçütü.** `tests/smp/run.sh` ile `kernel_plus/system/sched.c:1102` arasındaki tanısal bayrak uyuşmazlığını çöz. | Stok `make test-smp` AP üzerinde gerçek görev yürütmeyi ve sayaç ilerlemesini doğruluyor. Sadece işlemcilerin çevrimiçi olmasıyla geçmiyor; üretim günlüğüne sürekli tanılama eklenmiyor. |
| P1-1 | **Derleme ve yayın girdileri.** `tests/net/run.sh`, `tools/build_office.sh`, `tools/make_update.py` ile README’deki `tools/sig_keygen.py` referanslarını doğru kaynak veya desteklenen eşdeğerleriyle karşılaştır. | Gerçek ağ testi çağrılabilir. Yerel bağlantılar temiz. Office ve OTA araçları zorunlu ISO yolundan ayrıldı; paket üretiminin kendisi ayrıca doğrulanmalı. Uygulama manifestosu ile ISO içeriği tutarlı. WLF/OTA yayın güven köklerinin test anahtarlarından ayrıldığı doğrulanmış. İmzalı yayın ve anahtar değişimi ayrıca onay gerektirir. |
| P1-2 | **AFS doğrulaması.** `lib/afs.c`, `kernel_plus/system/caps.c`, `install/installer.c` ve `lib/media.c`. Salt okunur medya ile yazılabilir imajı ayır. | Yazılamayan ortam nedeni açık; yazılabilir denemede izin, paylaşım, yeniden bağlama ve journal kurtarma sonuçları ayrı. Atılabilir diskte BIOS/UEFI kurulum, GPT/ESP koruması, kesintili commit ve A/B geri dönüşü öncesi/sonrası veri karşılaştırılmış. |
| P1-3 | **BIOS q35 CD yolu.** `lib/media.c:media_init`, `lib/atapi.c` ve `lib/iso9660.c`. | Aynı ISO, belirlenmiş denetleyici ve süreyle `pc`/`q35` farkı açıklanmış. Desteklenen yapılandırma seçiciye ulaşıyor; desteklenmeyen durum sessiz başarı sayılmıyor. |
| P1-4 | **SDK ve grafik uygulama zinciri.** `sdk/toolchain/arctian-cc` çalıştırılabilirliği, musl sysroot, Wayland protokol kontrolü, `fetch.wlf`, BusyBox, katalog ve imzalı paketler. | Host protokol testi ve bağımsız sistemde POSIX test paketi ayrı sonuçlarla kaydedilmiş. `uname`, `rseq`, robust list, klasik/ELF WLF ve imza/izin retleri ayrı değerlendirilmiş. Firefox için katalog sahipliği, sandbox sınırları, kurulum, ilk pencere, girdi ve kapanış doğrulanmış. |
| P2-1 | **Tanılamayı genişletme önerisi.** Sürüm ve dışa aktarma eklendi. İsteğe bağlı disk durumu ve son açılış zamanı için güvenilir veri kaynağı ara. | Yalnız doğrulanabilen alanlar kullanılır. Özel veri korunur; tanılama disk onarımı yapmaz. |
| P2-2 | **Kapsamı genişlet.** Gerçek aygıt matrisi, OTA geri dönüşü, uzun SMP/AFS çalışması, kare süreleri, Linux portuna ait DRM/Wayland ve WLF uyumluluğu. | Her sonuçta hedef, cihaz/VM, sürüm, test, kanıt ve kalan sınır kayıtlı. Portta `scripts/test-*.py` ve `linux-test-*` ayrı değerlendirilir. Port planı için [mevcut yol haritasını](../migration/YOL-HARITASI.md) kullan. |

**Sıradaki doğrulama:** Onaylı ilk PR için R-02. Birleştirme izni diğer geliştirmeleri kapsamaz. Bitirilen veya iptal edilen işi sırada bırakma; durum ve devir kaydını aynı görevde güncelle.
