# Arctian OS · Kabuk tipografisi ve görsel doğrulama

Arctian'ın ortalanmış dock, sabitlenmiş kart ve bölüm düzeni ile Pond'un soldan hizalı kart, değişken kenar çubuğu ve çalışma alanı haritası ayrı kalır. Aynı metrikleri kullanırlar; aynı şablonu değil. Arctian varsayılandır. Geçiş **Ayarlar → Kişiselleştirme → Temalar** üzerinden yapılır.

## Gramercy yerine neden Newsreader?

[Dinamo'nun Gramercy örneği](https://abcdinamo.com/typefaces/gramercy) ve [tasarım notu](https://abcdinamo.com/news/gramercy-our-beautiful-dynamic-serif-wins-best-in-show), genişleyen fırça uçlarını, kalın ve ince çizgi farkını ve üç optik kesimi gösteriyor. Pond, özel sürümünün dağıtılmasına [izin vermiyor](https://github.com/bflycomputer/pond-interface/blob/580d98fb1f7943ccbf8b4fcdd38af7c69a82b41b/README.md). Referans metrikleri ticari fonttan değil, tasarımcının örneğinden ve [Pond başlatıcı görüntüsünden](https://github.com/bflycomputer/pond-interface/blob/580d98fb1f7943ccbf8b4fcdd38af7c69a82b41b/docs/media/sidebar-launcher-and-wifi.png) çıkarıldı. Kaynakta ve ISO'da Gramercy yoktur.

Üç SIL OFL 1.1 adayın dik, Regular (400), `opsz=20` kesimleri. x ve H için glif konturunun üst noktası / em; “o” için 1024 px maskenin orta yatay ve dikey eksenlerindeki dolu piksel sayısı oranı (eşik 127). Son sütun Türkçe örneğin kerning öncesi ilerleme toplamıdır. Bunlar seçim ölçüleridir; ekrandaki küçük punto çiziminin bire bir tahmini değildir.

| Aday | x/em | H/em | x/H | o kontrastı | Fotoğraf Görüntüleyici |
|---|---:|---:|---:|---:|---:|
| [Newsreader 1.003](https://github.com/googlefonts/Newsreader/tree/1ece6a8bfe5db1a2b90c76cc1fe5d3b2eed5dcf3) | 0,429 | 0,671 | 0,639 | 2,24 | 9,417 em |
| [Source Serif 4 4.004](https://github.com/adobe-fonts/source-serif) | 0,475 | 0,670 | 0,709 | 2,09 | 10,194 em |
| [Literata 3.103](https://github.com/googlefonts/literata) | 0,508 | 0,703 | 0,723 | 1,82 | 11,054 em |

İkinci denemede aynı uygulama isimlerinin görünür genişliğini büyük I yüksekliğine böldük. Referansın 1920×1080 PNG’sinde Install, Chrome, Figma yaklaşık 54, 69, 54 piksel; I 14 piksel. Oranlar **3,86 / 4,93 / 3,86**. 128 px raster ve `opsz=16` ile Newsreader **3,78 / 4,98 / 3,83**; Source Serif 4 **4,31 / 5,44 / 4,28**; Literata **4,23 / 5,32 / 4,15**. Küçük örnek ve görüntü yuvarlaması kesin font tanıma anlamına gelmez.

**Seçim:** Newsreader'ın daha dar çizimi, açık c/e ağızları, çift katlı a/g'si ve kalem izi gibi incelen vuruşları bu üç aday içinde en uygun dengeyi sağlıyor. Literata'nın gövdesi daha iri, Source Serif'in x yüksekliği örneğe daha yakın ama sözcükler daha geniş. Newsreader'ın küçük harfleri daha alçak ve bazı uçları farklıdır; bire bir kopya değildir. Ekranda çizgiler kaybolmasın diye yüksek kontrastlı afiş kesimi yerine `opsz=16`, kartlarda Medium seçildi.

## Üretim, lisans ve boyut

Copyright 2020 The Newsreader Project Authors (http://github.com/productiontype/Newsreader). Tasarım: Production Type. Değiştirilmiş dik Latin alt kümesinin aile adı **Arctian Reader**. [SIL OFL 1.1 ve telif metni](../../design/font/newsreader/OFL.txt) kaynakla ve ISO'da Temalar sayfasıyla taşınır. Lisansın satır sonundaki tek gereksiz boşluk temizlendi. [Pond bildirimi](POND.md) ayrıca gereklidir. Onay veya ortaklık iddiası yoktur.

- Sabit girdi: [Google Fonts, 97b86ff, ofl/newsreader](https://github.com/google/fonts/tree/97b86ff6f36da243cc5de16185f9e82eebec2970/ofl/newsreader), `Newsreader[opsz,wght].ttf`. SHA-256: `8a08d13f8a6c0d51be379a60af84f945f65369a67e509ee3c3bdcc421254d7c1`.
- Yalnız yeniden üretim için fontTools 4.61.1: `python3 tools/prepare_newsreader.py '/kaynak/Newsreader[opsz,wght].ttf'`. [Üretici](../../tools/prepare_newsreader.py) kaynak özetini, Türkçe glifleri, ağırlıkları ve GPOS kayıtlarını denetler. Üretilen dosyaların ikinci koşuda bire bir eşleştiği doğrulandı. Normal derlemede fontTools, ağ, FreeType, HarfBuzz veya Linux servisi gerekmez.
- 400/500/600/700 için sırasıyla 64.020 / 64.188 / 64.240 / 64.212 bayt. Toplam **256.660 bayt**; önceki tek DejaVu Serif Bold 356.668 bayttı. Orijinal DejaVu dosyaları silinmedi; bu yüzeye artık bağlanmıyor. Mevcut Inter, IBM Plex ve sistem fontları ayrı kalır.
- `hhea` kutusu, tutulan gliflerin ortak üst/alt sınırına (1801 / −519; em 2000) ayarlandı. Dil kapsamı Latin odaklıdır; eksik gliflerde Inter devralır. Ticari glif, sentetik kalınlık veya çalışma anında değişken font motoru yoktur.

## Tipografik roller ve geometri

| Rol | Uygulama |
|---|---|
| Regular 400 | Pond arama alanı |
| Medium 500 | Pond kartları, tema adları, hızlı ayar, ağ, bildirim ve takvim başlıkları |
| Semibold 600 | Arctian Başlat bölüm başlıkları, Ayarlar sayfa başlıkları ve Pond geç açılış yazısı |
| Bold 700 | Güç iletişim kutusunun kısa başlığı |
| Mevcut sans aileleri | Gövde, durum satırları, ikincil bilgi, kısayollar ve saat. Uygulama metinleri topluca değiştirilmez. |

[typography.c](../../desktop/typography.c) ve [typography.h](../../desktop/typography.h) kabuk içindir, ASI değildir. `ui_unit` ekran ölçeğini sınırlı bir eğriye taşır. İki satırlık başlık alanı, gerçek fontun satır yüksekliği, aralığı ve LVGL'nin aynı sarma genişliğiyle ölçülür. Bir ve iki satırlı metin aynı bölgede ortalanır; daha uzun adlarda üç nokta kullanılır. Butonlarda H kutusu, baseline ve ascender optik merkezi verir. İkon yuvası sabit tasarım oranındadır; görünen alfa kutusu ortalanır, tüm yuvayı dolduran görseller gerekirse küçültülür. Kaynak bitmap ve ortak ikon önbelleği değiştirilmez.

TinyTTF'nin mevcut A8 gri tonlu rasterizer'ı korunur. Karakter çiftleri için `LV_FONT_KERNING_NORMAL` açıktır; zorla harf açmak veya yapay kontur kalınlaştırmak yerine GPOS ve doğal ilerlemeler kullanılır. Alt piksel çizim veya yeni bir rasterizer iddiası yoktur. 14–42 px yüzler ağırlık ve boyutla tembel yüklenir, yüz başına glif önbelleği 64'tür. Inter'in önceki 16 girdilik önbelleği dolunca izlenmeyen nesne üretmesi yerine mevcut 8–240 px aralığı doğrudan indekslenir. Açık pencerenin kullandığı nesne serbest bırakılmaz.

## Tekrar deneme

1. Mevcut Pond ağacında ve güncelleme sonrasında aynı sanal donanımı, ekran modunu ve RTC başlangıcını kullan. Her çıktı için orijinal framebuffer boyutunu denetle; görüntüleri yeniden boyutlandırma.
2. Arctian'da **Win → Tab → Esc**, ardından Ayarlar'dan Pond'u seç. **Win → Tab** ile ilk kartın odağını kontrol et. Fotoğraf Görüntüleyici’nin iki satırı, komşu başlıklar, saat ve kısayolları karşılaştır. Aramayı tek sonuca daralt; giriş kutusu hareket etmemeli.
3. Terminal'de göndermeden bir komut yaz. Haritadan Ayarlar'ı aç, Arctian'a dön, Ayarlar'ı küçült ve Enter'a bas. Ayrı denemede Terminal'i Minimap üzerinde ikinci satıra taşı ve orada komut çalıştır.
4. Görünüm'den çözünürlüğü değiştir. “Aktif” etiketi talebi değil, gerçek mod değişimini izlemeli. **1280×720, 1920×1080 ve 2560×1440** başlatıcılarını karşılaştır. 1080p Pond görüntülerinde açık Ayarlar penceresi bilinçli olarak arkada kalır.
5. Kalıcılığı salt ISO ile değil, normal derlemenin ayrı bir atılabilir AFS disk kopyasında dene. Yeni kullanıcı → Pond → soğuk açılış → Arctian → ikinci soğuk açılış. Sadece test imajı kullan.

[Sonuçlar ve ölçüm sınırları](PROJECT_STATE.md) · [Karar](DECISIONS.md) · [Takip](TASKS.md)
