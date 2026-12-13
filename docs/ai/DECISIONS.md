# Arctian OS karar kayıtları

**12–13 Aralık 2026 · ilk inceleme `28b0cab`, entegrasyon tabanı `bff8966`.** Aşağıdaki kayıtlar yürürlükteki talimatları, kodda gözlenen seçimleri ve açık kararları birbirinden ayırır. İnceleme aşamasında yeni bir işletim sistemi mimarisi kabul edilmedi.

## K-01 · Bağımsız çekirdek önceliklidir

**Durum:** Proje sahibinin talimatı. Arctian OS’yi Linux tabanlı varsayma. [Kök Makefile](../../Makefile) ve [Linux masaüstü Makefile’ı](../../linux/desktop-host/Makefile) farklı hedeflere sahiptir.

**Gerekçe:** [Migrasyon analizi](../migration/ANALIZ.md) bir geçiş planı tarif eder; bu plan `main_kernel` ve `kernel_plus` kaynaklarının yerini almış değildir. Kabuk ve bazı başlıklar ortak olduğundan bir port değişikliği bağımsız derlemeyi etkileyebilir.

**Sonuç:** Her görev ve doğrulamada hedef belirt. Çekirdeği emekliye ayırma, bir hedefi silme veya varsayılanı değiştirme gibi kararları bu plandan türetme. Bunlar ayrıca onay gerektirir.

## K-02 · Sabit modül yerleşimi ile ASI sözleşmesini birlikte koru

**Durum:** Gözlenen mimari. `config/layout.json`, linker betikleri ve `include/arctian/memory_map.h` birbirini tamamlar. `asi_t` farklı modüller arasında işlev tabloları taşır.

**Gerekçe:** Kök Makefile’daki `MAIN_C` ve `KP_C` ayrımı WLF yükleyicisinin ve kullanıcı adres alanı kodunun erken çekirdeğin BSS sınırını aşmasını önlemeyi amaçlar. Bir başlık değişikliği yalnızca çağrı yerini değil eski/yeni sağlayıcıları da ilgilendirir.

**Sonuç:** Modül adresi, ABI, alan sırası veya tip değişiminde tüm üretici/tüketicileri ve paket boyutunu incele. Sadece yeni derlenmiş tek bir modülün başarısı eski bir modülle ikili uyumluluğa kanıt değildir.

## K-03 · Uygulama biçimini güvenlik sınırı sayma

**Durum:** Gözlenen mimari ve koruma kuralı. [WLF başlığında](../../include/arctian/wlf.h) native, bytecode ve ELF bayrağı farklı yürütücülere gider.

**Gerekçe:** Kabuk içindeki gömülü uygulama, libWolf aracılı native süreç ve POSIX ELF farklı güven ve bellek sınırlarına sahiptir. İmza, checksum, çalışma izni ve Ring-3 birbirini tamamlar; hiçbiri ötekini ispatlamaz.

**Sonuç:** Güvenlik iddiasına yürütme yolunu ekle. İmza gereksinimini veya izolasyon denetimini örnek çalışsın diye gevşetme. SDK paketini dağıtıma hazır saymak için imza ve ilgili hedefte çalıştırma ayrı ayrı doğrulanmalı.

## K-04 · AFS ve OTA’yı veri bütünlüğü açısından birlikte değerlendir

**Durum:** Gözlenen mimari ve koruma kuralı.

**Gerekçe:** [Sistem yuva sınırları](../../include/arctian/superblock.h), [AFS başlangıcı](../../lib/afs.h) ve [kurulumcu](../../install/installer.c) aynı disk alanını tarif eder. Gecikmeli metadata yazımı nedeniyle bir yazma çağrısının dönüşü, yeniden açılıştaki veri bütünlüğünün kanıtı değildir.

**Sonuç:** Düzen, commit veya güncelleme değişikliklerinde yalnız atılabilir test imajlarıyla yazma, flush, yeniden bağlama ve geri dönüşü ayrı ayrı doğrula. Geçiş planı olmadan disk biçimini veya sınırları değiştirme.

## K-05 · Kabul ölçütünü hedefin gözlenebilir sonucuna bağla

**Durum:** İnceleme yöntemi. [Kanıtlar](PROJECT_STATE.md) içinde `test-smp` bir derleme seçeneğine bağlı kayıt ararken, izolasyon kontrolündeki erken başarı satırını başka bir yapılandırmada panik izledi.

**Sonuç:** Test kodunu ve üretici kodu birlikte incele. Stok sonuç, araç zinciri karşılaştırması ve ek tanısal deneme ayrı tutulur. Önyükleyici işareti, çekirdek geçişi, ilk kare, etkileşim, diskte kalıcılık ve gerçek donanım farklı kabul seviyeleridir.

## K-06 · Bağımsız hedefin çalışma zamanı bildirimlerini host glibc’den ayır

**Durum:** 12 Aralık 2026, #10 (`49bc088`). Ubuntu 24.04’te host başlıklarının ürettiği `__*_chk` çağrıları freestanding bağlayıcıda çözümlenemiyordu. [Yerel başlıklar](../../include/freestanding) mevcut `lib/util.c`, `lib/mbedtls_port.c` ve CRT işlevlerini bildirir; genel fortification ayarları değişmez. Çalışma zamanı işlevlerini yeniden yazmak veya sahte sembol eklemek gerekmiyor.

**Sonuç:** Değişiklik kök Makefile ve iki başlık ile sınırlı. Tüm host bağımlılıklarını veya başlığı hiç içermeyen terminaldeki GCC 14 hatasını çözmüyor. [Teknik rapordaki](PROJECT_STATE.md) bağlama ve derleme sonuçlarını ayrı izle.

## K-07 · Tanılamada gerçek çalışma durumunu göster

**Durum:** #12 ile `bff8966` tabanına girdi. [ASI](../../include/arctian/asi.h) aygıt satırları genişletildi; yeni syscall veya ASI işlev işaretçisi eklenmedi. Yalnız tanınan PCI aygıtını etkin sürücü sayma. Ekranda VMM’nin gördüğü bellek ve çevrimiçi mantıksal işlemciler gösterilir.

## K-08 · Çakışan bağlam kayıtlarını tek kümede tut

**Durum:** 13 Aralık 2026. #10 zaten #9’un devamıdır; #11 aynı altı belgeyi ayrı oluşturdu. İki dalın geçmişini koru, #11 düzeninde Ubuntu ve Debian kanıtlarını revizyon ve ortam bazında ayır. Aynı başlıkta iki kayıt tutmak yerine yeni sonuçla eski ölçümün kapsamını açıkça belirt. #10’un kodu aynen korunur. Daha önce ayrı teslim edilen açılış testi bu değişikliğin parçası değildir.

## K-09 · Tek sürüm etiketi, iki doğrulanmış ISO

**13 Aralık 2026 · `b9e4124`.** [Mevcut yayın akışında](../../.github/workflows/release.yml) yeni `v<version.json değeri>` etiketi kurulum ISO’sunu, debug önizlemesini ve `SHA256SUMS.txt` listesini birlikte gerektirir. `make debug` normal ISO yolunu da kullandığı için ayrı kaynak kopyasında çalışır. OTA yalnız normal nesnelerden üretilir; eksik araçlar veya imza anahtarı imzasız paket üretme gerekçesi değildir. Mevcut bir araç hata verirse veya üretilen imza doğrulanmazsa yayın durur.

**Yetki ve sonuç:** Derleme işi depoyu yalnız okur; yazma izni sadece kaynak kodunu çalıştırmayan yayın işindedir. Etiket hâlâ aynı commit’i gösteriyorsa ve sürüm veya taslak yoksa `gh release create --verify-tag` iki ISO’yu birlikte yayımlar. Kararlı sürüm `--latest`, tireli ön sürüm `--prerelease` kullanır. Etiket oluşturmak, eski sürümlere dosya eklemek veya yarım taslağı değiştirmek bu akışın görevi değildir.

## Açık kararlar

- Linux portunun gelecekteki dağıtım statüsü ve sürümleme ilişkisi belirlenmedi. Şimdilik bağımsız hedef korunur.
- CI’ın desteklemesi gereken derleyici matrisi ve imzalı uygulamaların sürüm girdisi olarak sağlanma yöntemi kesinleşmedi. Tek bir GCC 13 derlemesi sürüm politikası değildir.
- Yeni karar eklerken tarih, durum, dayanak commit, gerekçe, etkilenen sözleşme, varsa onay ve doğrulama ölçütünü kaydet. Hipotezi karar olarak kaydetme.
