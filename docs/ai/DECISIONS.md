# Arctian OS karar kayıtları

**12 Aralık 2026 · temel `28b0cab`.** Aşağıdaki kayıtlar yürürlükteki talimatları, kodda gözlenen seçimleri ve açık kararları birbirinden ayırır. İnceleme aşamasında yeni bir işletim sistemi mimarisi kabul edilmedi.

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

## Açık kararlar

- Linux portunun gelecekteki dağıtım statüsü ve sürümleme ilişkisi belirlenmedi. Şimdilik bağımsız hedef korunur.
- CI’ın desteklemesi gereken derleyici matrisi ve imzalı uygulamaların sürüm girdisi olarak sağlanma yöntemi kesinleşmedi. Tek bir GCC 13 derlemesi sürüm politikası değildir.
- Yeni karar eklerken tarih, durum, dayanak commit, gerekçe, etkilenen sözleşme, varsa onay ve doğrulama ölçütünü kaydet. Hipotezi karar olarak kaydetme.
