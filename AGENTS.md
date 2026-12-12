# Arctian OS geliştirme kuralları

Kullanıcıyla Türkçe iletişim kur. Kaynaktaki teknik adları, API ve kod stilini koru.

## Her oturumun başında

1. `git status -sb`, `git log -10 --oneline --decorate` ve `git rev-parse HEAD` ile dalı, yerel değişiklikleri ve son commitleri kontrol et. Başkasının çalışmasını silme veya üzerine yazma.
2. Bu dosyayı ve [devir notunu](docs/ai/HANDOFF.md), [mimariyi](docs/ai/ARCHITECTURE.md), [teknik durumu](docs/ai/PROJECT_STATE.md), [kararları](docs/ai/DECISIONS.md), [görevleri](docs/ai/TASKS.md) oku. Kayıtlı kaynak revizyonundan sonraki ilgili diff'i incele. Bağlam kaybolursa bu adımları tekrarla; tahminle devam etme.
3. `version.json`, README, CHANGELOG ve ilgili `docs/` sayfalarını kaynakla karşılaştır. Eski bir sürüm notunu, ekran görüntüsünü veya commit mesajını güncel test kanıtı sayma. Çelişkinin nedenini araştır ve raporla.

## Değişiklik sınırları

- Arctian OS kendi bootloader ve çekirdeğine sahip bağımsız bir işletim sistemidir. Varsayılan hedef yerel Arctian'dır. `linux/desktop-host/` ve `debian/` ayrı porttur. Bir hedefin davranışını diğerine atfetme; ortak `desktop/` ve `include/arctian/` değişikliklerinde ikisini de değerlendir.
- Önce mevcut implementasyonu, çağıranları, veri sahipliğini, derleme yolunu ve regresyon riskini incele. Kök nedeni saptayıp planı oluştur; ardından yalnızca görevle ilgili değişiklikleri yap. Gereksiz yeniden yazım, geçici çözüm, sahte başarı, stub, placeholder veya hardcode ekleme.
- Kernel ABI ve yapı yerleşimini, Ring-3 sınırını, bellek güvenliğini, SMP kilit ve bağlam sözleşmelerini, BIOS/UEFI önyüklemesini, AFS ve OTA bütünlüğünü koru. İmzalama sırlarını depoya veya loglara koyma. Testleri veya güvenlik kontrollerini gevşetme.
- Büyük mimari değişiklikler, geri dönüşü zor işlemler ve gerçek diske yazma öncesi açık onay al. Varsayılan test ortamı geçici imajlı QEMU'dur. Onaysız birleştirme yapma.

## Doğrulama ve devir

Değişikliğe uygun mevcut derleme ve testleri kullan; giriş noktaları ve kapsamları [teknik durumda](docs/ai/PROJECT_STATE.md). Gerçek çağrı, hedef, bayraklar, gözlenen sonuç ve eksikleri yaz. Dosya, fonksiyon, syscall, API veya test sonucu uydurma. Derlemeyi çalışma testi, atlanan testi başarı diye bildirme.

Önemli bulguları çalışma ilerledikçe kaydet. Görev sonunda ilgili `docs/ai/` belgelerinde değişen dosyaları, karar ve gerekçeleri, doğrulama sonuçlarını, açık riskleri ve sonraki somut adımı güncelle. Mevcut kılavuzları kopyalama; bağlantı ver. Kullanıcıya sonucu ve doğrulanmayan kısmı ayrı bildir.
