# Pond Interface • yerel Arctian kabuğu

**Ayarlar → Kişiselleştirme → Temalar** bölümündeki iki kutucuk masaüstü düzenini değiştirir. Tıklayın veya **Tab** ile seçip **Enter** ile uygulayın. Varsayılan **Arctian OS**'tur. Görünüm sayfasındaki uygulama teması, kontrast, vurgu rengi ve varsa özel duvar kâğıdı ayrı ayarlardır.

## Kullanım

Kartların arka planı mevcut Arctian duvar kâğıdından ve Pond'un yerel manzara çiziminden üretilir. Etkin bir özel `.wp` iki düzende de geçerli olduğundan o durumda ikisi de aynı görseli kullanır. Kartlar yerleşim önizlemesidir, açık uygulamaları yakalayan ekran görüntüsü değildir. 320×180 XRGB8888 örnek başına 230.400 baytlık piksel alanı sayfa kapandığında serbest bırakılır; ayırma başarısızsa düzen işaretleri ve seçim kullanılabilir kalır.

- **Ara / Win:** Uygulama başlığı, paket adı veya kategoriye göre süzün. `goruntu` ile `görüntü` eşleşir; `I/i/ı/İ` aramada aynı kabul edilir. Enter ilk sonucu açar; Tab ile kartlara geçebilir, Esc veya dışarıya tıklayarak kapatabilirsiniz.
- **Minimap:** Her satır mevcut bir çalışma alanıdır. Numaraya tıklayarak alanı değiştirin. Simgeye tıklamak pencereyi geri getirir ve odaklar. Başka bir satıra sürüklemek pencereyi taşır. Boş nokta o alanda başlatıcıyı açar. Üçten fazla pencere varsa satırın sağındaki okla sayfa değiştirin.
- **Kenar çubuğu:** Saat takvimi açar. Etkin pencerenin altında küçültme, büyütme/geri yükleme ve kapatma kontrolleri bulunur. Bildirim, ağ, hızlı ayar, kilit, güç ve Ayarlar düğmeleri Arctian'ın mevcut işlevleridir. Alttaki ok çubuğu daraltır. Pencere sol kenarı kaplıyorsa tek ince tutamaç kalır. Çubuğu açmak için fareyi ekranın sol sınırına götürün.
- **Kalıcılık:** Yazılabilir normal kullanıcı diskinde her kullanıcı için tercih kaydedilir. Kalıcı yazma yapılamadığında Temalar sayfası bunu belirtir. Disksiz debug ISO, yeniden başlatma testi için uygun değildir.

## Kaynak ve davranış eşlemesi

Referans: [Butterfly Interaction, Pond Interface, 580d98f](https://github.com/bflycomputer/pond-interface/tree/580d98fb1f7943ccbf8b4fcdd38af7c69a82b41b). Bu bir QML veya Linux uyumluluk katmanı değildir. Aynı LVGL nesneleri, mevcut pencere kayıtları ve ASI servisleri kullanılır.

| Referans | Arctian karşılığı ve farkı |
|---|---|
| `shell/Sidebar.qml`, `shell/calendar/`, `shell/Theme.qml` | [pond.c](../../desktop/pond.c) ayrı saydam kartlar, gerçek saat, ses ve ağ durumu, pil varsa pil bilgisi, son bildirim ve iki genişlik sunar. Etkin pencerenin konumu kaydedilip değiştirilmez. |
| `shell/minimap/Map.qml`, `WindowIcon.qml` | Niri yerine [windows.c](../../desktop/windows.c) içindeki `g_recs`, `workspace_count`, `workspace_apply` ve `workspace_switch` kullanılır. Arctian'da alan sayısı 1–4, taşıma satırlar arasıdır. Ek sanal sütun yöneticisi yoktur. |
| `docs/media/sidebar-launcher-and-wifi.png` | Merkezde üç sütunlu, dar ekranda iki sütunlu arama. [startmenu.c](../../desktop/startmenu.c) ile aynı eşleştirme, uygulama görünürlüğü ve `open_registry_app` yolu; ayrı izin akışı yoktur. Ağ ve ses kontrolleri yalnızca var olan sürücünün sağladığı veriyi kullanır. |
| `shell/themes/Daylight.qml`, `shell/Motion.qml`, `wallpaper/daylight/SkyState.js` | Koyu nötr zemin, açık başlıklar, limon yeşili odak halkası, ölçeklenen köşeler ve eş aralıklı kartlar; hareket azaltma seçeneği korunur. [pond_scene.c](../../desktop/pond_scene.c) etkinleştirme anındaki saate göre gökyüzü, dağ ve su yansımalarını bir kez çizer. Sürekli gökyüzü simülasyonu veya konum servisi çalıştırmaz. |
| `docs/media/lock-screen.gif`, `plymouth/pond.script` | [lock.c](../../desktop/lock.c) hesap seçimi sahnesinde görsel değişiklik. Normal açılışta tercih okunabildiğinde, oturum ekranının üzerinde bir kez Arctian işareti belirip söner. Hareket azaltılmışsa gösterilmez. Firmware, erken boot, disk parolası, kimlik doğrulama ve debug oturum atlama yolu değişmez. |

[settings.c](../../desktop/settings.c), mevcut `get_int` / `set_int` yoluyla `shell_theme` ve salt durum anahtarı `shell_theme_status` değerlerini verir. AFS'teki mevcut `settings.cfg` içinde `theme_<UID-hex>_<ad-özeti-hex>` anahtarının yalnız tam `pond` değeri alternatifi seçer. Ad özeti, aynı UID farklı bir ada verildiğinde önceki tercihin taşınmasını azaltır; yetki kontrolü değildir. Tanınmayan veya eksik değer Arctian'dır. Yükleme başarısızsa kayıtlı değer otomatik değiştirilmez. Mevcut kabuk, kullanıcı açıkça geçiş yapana kadar açıktır.

## Lisanslar ve dağıtım

- Pond kaynak lisansı [BSD-3-Clause](https://github.com/bflycomputer/pond-interface/blob/580d98fb1f7943ccbf8b4fcdd38af7c69a82b41b/LICENSE). Copyright (c) 2026, Butterfly Interaction Inc. İzin koşulları ve sorumluluk reddi eksiksiz [pond_notice.h](../../desktop/pond_notice.h) içinde ve derlenen sistemde **Temalar → Lisanslar → Metinleri göster → Pond Interface / Lisans** kartında bulunur. Dağıtımda bu bildirimi koruyun. Resmî onay veya ortaklık iddiası yoktur.
- [Referans README](https://github.com/bflycomputer/pond-interface/blob/580d98fb1f7943ccbf8b4fcdd38af7c69a82b41b/README.md) uyarınca Pond Gramercy dağıtılamaz. Pond fontu, katalog fotoğrafı, hazır duvar kâğıdı, simge paketi, logo veya ekran görüntüsü bu yamaya alınmadı. Sahne ve kilit geometrisi yerel olarak çizilir; simgeler mevcut Arctian varlıklarından veya yeni vektör çizimlerinden gelir.
- İki kabukta [Newsreader tabanlı Arctian Reader](TYPOGRAPHY.md) kullanılır. Dört alt küme ve [SIL OFL 1.1 metni](../../design/font/newsreader/OFL.txt) birlikte dağıtılır; Temalar'da ayrı lisans kartı vardır.
- İlk Pond çalışmasındaki tek DejaVu Serif Bold artık bu hedefe bağlanmaz. Depodaki `design/font/` dosyalarının gömülü lisans kayıtları denetlendi: IBM Plex Sans (IBM, 2018), Inter (Inter Project Authors, 2016), Manrope (Manrope Project Authors, 2019) [SIL OFL 1.1](https://openfontlicense.org/open-font-license-official-text/); DejaVu Serif Bold [Bitstream Vera lisansı](https://dejavu-fonts.github.io/License.html), Bitstream 2003, DejaVu değişiklikleri kamu malı. Mevcut font dosyalarını ve gömülü bildirimlerini koruyun.

[Doğrulama ve kapsam sınırları](PROJECT_STATE.md) · [Mimari karar](DECISIONS.md)
