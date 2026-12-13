# Arctian OS geliştirme kuralları

Bu depo için teknik iletişim dili Türkçedir. Kodun mevcut adlandırmasını ve teknik terimleri koru.

## Oturumu başlat

1. Kök dizinde `git status --short --branch`, `git rev-parse HEAD`, `git log -n 10 --oneline --decorate` çalıştır. Kullanıcının değişikliklerini, bulunduğun dalı ve hedefi belirle. Kaydedilmemiş işi silme, üzerine yazma veya kendi değişikliğine katma.
2. [Devir notu](docs/ai/HANDOFF.md), [teknik durum](docs/ai/PROJECT_STATE.md), [görevler](docs/ai/TASKS.md), [kararlar](docs/ai/DECISIONS.md) ve [bağımlılık haritasını](docs/ai/ARCHITECTURE.md) oku. Kayıtlı temel commit ile çalışma ağacı farklıysa ilgili değişiklikleri incele. Bu metinler eskiyse tahmin yürütme; kaynak, yapılandırma, Git geçmişi ve testlerden bağlamı tekrar kur.
3. Talebi doğru hedefe bağla. Arctian OS kendi x86_64 çekirdeğine sahiptir. Kök `make pack` bağımsız sistemi, `make linux-iso` ayrı Debian canlı sistemini üretmeyi hedefler. `linux/desktop-host/`, aynı kabuğu Linux kullanıcı alanına bağlar. Birinin çıktısı diğerini kanıtlamaz. Ortak `desktop/` veya `include/arctian/` değiştiğinde iki hedefi de değerlendir. Hedefi sessizce değiştirme.

## Her görevde

- Önce ilgili kodu, çağıranları, veri sahipliğini, mevcut implementasyonları, testleri ve derlemeye gerçekten giren dosyaları araştır. Aynı işi yapan ikinci bir fonksiyon yazma. Planı, bağımlılıkları, regresyon riskini ve kabul ölçütünü belirle.
- Sadece istenen kapsamı değiştir. İnceleme görevi bir onarım izni değildir. Büyük mimari değişiklikler, kalıcı veri veya disk işlemleri ve geri dönüşü zor adımlar öncesinde açık onay al. Açık onay olmadan push, PR açma, birleştirme veya yayınlama yapma.
- Kernel ABI, `asi_t`, syscall numaraları, WLF/AMOD düzeni, Ring-3/CR3 ayrımı, sayfa izinleri ve kullanıcı belleği kontrollerini koru. SMP eşzamanlılığı, BIOS/UEFI açılışı, AFS bütünlüğü ve OTA geri dönüşü ortak kabul koşullarıdır.
- Kök nedeni göster. Gerçek bir hatayı başarılı dönüş, boş uygulama, gereksiz stub, placeholder, hardcode, devre dışı tanılama veya gevşetilmiş testle saklama. Güvenlik denetimlerini gevşetme. Çalışan yolu koru.
- Dosya, fonksiyon, API, syscall ve test sonucu uydurma. Çelişki varsa önce devredeki hedefi ve sürümü doğrula; kaynak ile eski belge arasındaki farkı kanıtıyla söyle. Bir özelliğin tanımlı olması, derlenmesi, paketlenmesi ve çalışması ayrı sonuçlardır.
- Mevcut derleme/test yollarını kullan. Araç zinciri değiştiğinde ayrı temiz çalışma ağacı kullan: kök Makefile nesne anahtarı derleyici kimliğini içermez. Önyükleme/kurulum denemelerini yalıtılmış sanal makine ve atılabilir imajla sınırla. Gerçek disk veya yayın anahtarı kullanma. İmzalama sırlarını depoya veya günlüklere yazma.
- Raporlarken komutu, ortamı, hangi aşamaya ulaşıldığını, hataları ve çalıştırılmayan testleri ayır. Pozitif log işaretinden sonraki panikleri, atlanan testleri ve doğrulanamayan özellikleri de belirt.

## Kalıcı bağlamı koru

Uzun işlerde önemli sonuçları oluştuğu anda ilgili dosyaya geçir. Görev sonunda değişen dosyaları ve nedeni, kararları, açık sorunları, denenen komutları ve sonuçlarını, sıradaki tek somut adımı güncelle. Yeni oturumun giriş noktası `docs/ai/HANDOFF.md` olsun. Mevcut eşdeğer belgeyi kullan; aynı bilgiyi birden çok yerde tutma. Ham günlük, anahtar, kullanıcı bilgisi, oturuma özgü yerel yol veya büyük derleme çıktısını depoya koyma.

Sürüm ve hedef değiştikçe [README](README.md), [değişiklik günlüğü](CHANGELOG.md), [sürüm kaydı](version.json) ve [derleme rehberini](docs/derleme.md) gerçek kodla karşılaştır. Belgeleri düzeltme yetkisi yoksa çelişkiyi raporla.
