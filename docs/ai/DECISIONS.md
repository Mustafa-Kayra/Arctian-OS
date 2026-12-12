# Kararlar ve gerekçeleri

Yeni karar eklerken kapsamı, gerekçeyi, durumu ve dayanağı yaz. Kaynakta gözlenen bir tercih, yeni bir mimari değişiklik için onay değildir.

## 2026-12-12 — Çalışma ilkeleri

- **Kabul edilen kapsam:** Proje sahibinin talimatıyla varsayılan hedef bağımsız Arctian OS. Debian portu depoda bulunan ikinci bir hedeftir. Portun bulunması çekirdeğin değiştirildiğini, [migrasyon planı](../migration/YOL-HARITASI.md) ise kalan aşamaların onaylandığını göstermez. Hedef değiştirmek, portu silmek veya büyük bir mimari değişiklik yapmak ayrı onay gerektirir.
- **Kanıt politikası:** Kaynak incelemesi, başarılı derleme, QEMU seri işareti ve uçtan uca doğrulama ayrı kaydedilir. Hedef, revizyon ve derleme bayrakları farklıysa sonuçlar birleştirilmez. Amaç bir portun veya eski sürümün testini diğerine taşımamaktır.
- **Belge sınırı:** `AGENTS.md` çalışma kurallarını, `docs/ai/` güncel bağımlılıkları ve devir bilgisini tutar. Sürüm kayıtları ve kılavuzlar kendi yerinde kalır. İlk incelemede kaynak, yapılandırma, workflow veya test değişikliği yapılmaz.

## Kaynaktan devralınan sözleşmeler

| Tercih | Gerekçe ve dayanak |
|---|---|
| Erken çekirdek ve `kernel_plus` ayrımı | Erken çekirdek BSS'inin kurulum modülüne taşmaması için WLF yükleyicisi ve kullanıcı adres alanı yardımcıları yalnızca `kernel_plus` içine bağlanır. `c0264be`, [Makefile](../../Makefile) ve [linker sınırı](../../main_kernel/linker.ld). |
| Klasik WLF ve POSIX ELF64 yollarının birlikte bulunması | `wolf_api_t` eski native uygulamaları masaüstü sembol adreslerinden ayırır. ELF64 yükleri farklı bir ABI kullanır; uzantı tek başına yürütme modelini seçmez. [Başlık](../../include/arctian/wlf.h) ve [yönlendirme](../../desktop/wlf.c). |
| Aynı kabuğun iki hedefte derlenmesi | LVGL ve ASI masaüstü kodunun tekrar kullanılmasını sağlar. Portun host hizmetleri yerel çekirdeğin hizmetleriyle bire bir aynı değildir. `c39075b`, [ASI](../../include/arctian/asi.h) ve [host uygulaması](../../linux/desktop-host/asi_linux.c). |
| Diskte A/B yuva ve ayrı kullanıcı verisi | Güncelleme denemesinin sonucunu açılışta izlemek ve gerektiğinde önceki modüllere dönmek için [medya](../../lib/media.c), [güncelleme](../../desktop/update.c) ve [kabuk](../../desktop/main.c) aynı durumu paylaşır. Bu mekanizma tek başına veri kurtarma testi değildir. |

## 2026-12-12 — Yerel başlık sınırı

Bağımsız derleme, bellek/dize ve sınırlı biçimlendirme bildirimleri için [freestanding başlıklarını](../../include/freestanding) kullanır. Bunlar `lib/util.c`, `lib/mbedtls_port.c` ve masaüstü CRT'sindeki mevcut sembolleri bildirir. Böylece host glibc'ye özgü sarmalayıcılar linke girmez; çalışma zamanı işlevleri yeniden yazılmaz, sahte `__*_chk` sembolleri ya da genel `_FORTIFY_SOURCE` değişikliği eklenmez. Kalan host başlığı bağımlılıklarının tümü bu değişiklikle kaldırılmış değildir. Açık konular [görevlerde](TASKS.md).
