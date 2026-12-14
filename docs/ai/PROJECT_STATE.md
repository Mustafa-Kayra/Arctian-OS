# Arctian OS 1.4.1 | Teknik durum raporu

## 13 Aralık 2026 · Özel önizleme, rapor ve açılış denetimi

`7105772` + Pond/UI Polish + bu turun [kod ve belge kapsamı](HANDOFF.md). Sınanan kaynak ağacı `81329101fb740e9274f85b7fae5e109ea51d6516` (son belge kaydı hariç). Yalnız yerel aday. Varsayılan Arctian, Pond isteğe bağlı. Çekirdek, ASI, kimlik doğrulama, depolama biçimi, sürüm ve yayın akışı değişmedi. Aşağıdaki önceki kayıtlar tarihsel; özellikle GCC 14 engeli bu aday için artık geçerli değil.

| Ayrı temiz ağaç | Birim | Normal ISO · SeaBIOS / OVMF | Debug ISO · SeaBIOS / OVMF |
|---|---|---|---|
| `make -j4 CC=gcc-14 test-boot` (14.2) | 7/7 | seçici / seçici | ilk kare / ilk kare |
| `make -j3 CC=x86_64-linux-gnu-gcc-13 test-boot` (13.3) | 7/7 | seçici / seçici | ilk kare / ilk kare |

[Matris](../../tests/boot/README.md): QEMU 10.0.13 TCG, pc + SeaBIOS, q35 + OVMF, 4 vCPU ve 1024 MiB, ağ ve hedef disk yok. Her hedefin ardından beş saniye gözlem. Derleyici uyarıları var. `actionlint .github/workflows/boot.yml` geçti. Gerçek Actions çalışması yok. GCC 14.2 debug ISO: 60.200.960 bayt, SHA-256 `b5741e4b8d5ccc78d293d4203aca4369745a6a4f122dea48864534e964af9faa`, iki El Torito girdisi. ISO tarihi farklı bir derlemede özeti değiştirir.

**Ayrı etkileşimler (GCC 14.2, QMP girişleri ve gerçek PNG):**

- 1280×720: Başlat → Tab → Enter ile Ayarlar açıldı, eski menü uygulama altında kalmadı. `goruntu` ve `görüntü` Fotoğraf Görüntüleyici'yi buldu. UEFI'de her iki başlatıcıda `tarayıcı`, `tarayIcI`, `tarayici`, `tarayİcİ` tek Tarayıcı sonucuna gitti. Boş ve çoklu sonuçlar, Esc, temalar, takvim ve hızlı ayarlar gözlendi. Pond sol kenarında tek tutamaç ve fareyle açılma; 1920×1080 Pond, 2560×1440 Pond ve Arctian başlatıcı görselleri kontrol edildi. Tam uygulama matrisi bu yüksek çözünürlüklerde tekrarlanmadı.
- BIOS'ta standart `arctian.img` dosyasının atılabilir yazılabilir kopyalarında ilk kurulumda Win, ardından ayrı ayrı Atla ve tamamlama denendi. Her birinde Win → term → Enter ve `echo` Terminal'e ulaştı. Önceki ara sürümde yanlış odak tanılama düğmesini yeniden tetikleyebiliyordu. Son adayda fare ve Tab/Enter ile iki rapor oluştuktan sonra Terminal açılışı üçüncüyü yaratmadı. Dosya Yöneticisi → Belgeler → Metin Düzenleyici ile içerik okundu. Pond'da açık kullanıcı eylemiyle üçüncü çıktı üretildi.
- Aynı AFS ile VM soğuk başlatıldı. Pond tercihi geri geldi. [Denetleyici](../../tests/diagnostics/check_report.py) üç adet 222 baytlık UTF-8 raporu tam beklenen içerikle eşleştirdi; yeniden açma öncesi ve sonrası baytlar aynı. Disksiz debug'da başarısız yazım kullanıcıya bildirildi. Ayrı tanılama ağacında (`462be28`) geçici dosya çakışması da denendi; birleşik ağacın tekrarı değildir.
- Minimap ile etkin Terminal ikinci alana taşındı. Normal BIOS'ta parolasız test hesabının Pond kilidi ve Enter ile dönüş görüldü. UEFI debug'da mevcut `ARCTIAN_AUTOUSER` nedeniyle kilit doğrulaması yok. Gönderilmemiş komut Arctian → Pond (normal BIOS) ve Pond → Arctian (debug UEFI) geçişlerinde korunup çalıştı. Soğuk oturum açılırken Arctian arka planı kısa süre görülebiliyor; Pond, firmware değil oturum kabuğudur.
- Host tarafında değişen sekiz ortak nesne derlendi; arama karşılaştırması için 32 yerel doğrulama geçti. Linux masaüstünün tamamı, gerçek kurulum/yükseltme, VirtualBox, fiziksel donanım, eşzamanlı yazıcılar, güç kesintisi, parolalı doğrulama, uzun süreli performans, önceki öz-test/SMP ve OTA sorunları bu turda sınanmadı.

## 13 Aralık 2026 · İki kabukta arayüz ve tipografi

**Yerel durum:** `7105772` + önceki Pond ağacı `b5f33952e56982a342b0bb8160557d466aeb2383` + [tipografi ve yerleşim](TYPOGRAPHY.md). Bu kayıt, aşağıdaki ilk Pond denemesinden sonradır. Arctian varsayılan, mevcut kullanıcıya bağlı seçim ve iki kabuğun pencere yöneticisi korunur. ISO sürümü, ASI, bootloader, disk biçimi ve kimlik doğrulama değişmedi. GitHub'a yayın yapılmadı.

**Derleme:** Debian x86_64, GCC 13.3.0, `ARCTIAN_REQUIRE_UEFI=1`, `make -j7 debug` ve `make -j7 pack` geçti. Temiz ara ağaçta iki hedef derlendi, son 1440p Başlat düzeltmesinden sonra aynı ağaçta iki hedef yeniden derlenip son ikililer çalıştırıldı. GCC 14 ayrı kapsam; Terminal'in mevcut `memmove` ve `memcpy` uyarıları sürüyor. Artımlı değişiklikteki 13 C dosyası host tanımlarıyla `-fsyntax-only` geçti, dört font ve lisans nesneleri host Makefile'ı ile üretildi. Linux host bütünü bağlanmadı veya çalıştırılmadı.

**Font:** Dört statik alt küme ikinci üretimde bayt bayt eşleşti. Depodaki TinyTTF'nin kullandığı `stb_truetype_htcw.h` ile ayrı host sınaması: 4 ağırlık × 12 Türkçe glif × 14–42 px aralığında 29 boyut = **1.392 bitmap**. Hepsi dolu ve ara gri ton içeriyor. 400/500/600/700 sırasıyla AV kerning −176/−183/−191/−199, To −213/−206/−198/−191 font birimi. Her küçük boyutta aynı görünür piksel kayması beklenmez.

**Sanal oturumlar:** QEMU 10.0.13 TCG, CPU max, 4 vCPU, 1024 MiB, standart VGA/BGA, ağ kapalı. Fare ve tuşlar QMP üzerinden. Kareler doğrudan emülatörden; arka plan için RTC başlangıcı sabitlendi. Son koşuların seri günlüklerinde panic/fatal görülmedi.

| Ortam | Gözlem |
|---|---|
| UEFI / OVMF q35, disksiz debug, 1280×720 | Arctian Başlat, Tab ve Esc; Ayarlar'dan canlı geçiş ve geçici seçim uyarısı. Pond başlatıcıda arama, Tab, Esc ve Enter. Terminal'de yazılan ama gönderilmeyen `echo pond`, Arctian'a geçince aynı pencerede kaldı. Enter ve ardından `echo arctian` doğru çıktı verdi. |
| BIOS / SeaBIOS pc, disksiz debug, 1280×720 | Temalar'da Tab + Enter, daraltma/açma, hızlı ayarlar, bildirim merkezi, takvim ve güç diyaloğundan İptal. Terminal Minimap ile birinci alandan ikinciye taşındı ve yeniden odaklandı; `echo map` sonucu gözlendi. |
| BIOS, disksiz debug, iki kabuk | Ayarlar → Görünüm yolundan 1920×1080 ve 2560×1440. Her iki arayüzde gerçek çözünürlükte başlatıcı; yeni modda “Aktif” doğru satıra geçti. Önceki sürümle eş sahneler karşılaştırıldı. |
| BIOS, normal derlemenin atılabilir 256 MiB AFS disk kopyası | Yeni, parolasız test kullanıcısında varsayılan Arctian. Pond seçimi sonrası aynı diskle soğuk açılışta Pond geldi. Arctian tekrar seçildi; ikinci soğuk açılışta dock ve özgün masaüstü geri geldi. Gerçek kullanıcı hesabı veya fiziksel disk kullanılmadı. |

**Görüntüden düzeltmeler:** Önceki başlatıcıdaki son satır kırıntısı ve tek sonuçta boşta kalan satırlar kaldırıldı; arama kutusu sabit. Seçim, hover ve klavye odağı ayrıldı. Ölçek değişiminde kalan eski “Aktif” ve 1440p'de birincil yazıyı geçen ikincil metin düzeltildi. Arctian geçişinde taşan yay eğrisi yerine 160 ms ease-out; Pond'da hareket azaltmaya saygılı 150 ms görünme. Bunlar ayarlanan sürelerdir, ölçülen kare süreleri değildir.

**Piksel kontrolü:** 720p Pond ikinci satırında Dosya Yöneticisi / Fotoğraf Görüntüleyici / Hesap Makinesi için açık renkli yazı sınırlarının dikey merkezleri, önce **404 / 394,5 / 404 px**, sonra **398 / 398 / 398 px**. Ölçüm aynı boyuttaki iki görüntüde y=373…422 aralığında kart başına, her RGB kanalı >140 olan piksellerin en üst ve en alt satır ortalaması. Güç diyaloğunda dört eş 120×38 düğmenin metin kutuları yatayda merkezden en fazla 0,5 px ayrıldı. Bunlar belirli örneklerin ölçümüdür.

**Boyut ve süre sınırları:** Debug `desktop.bin` 7.705.648 → 7.615.536 bayt, ISO 60.188.672 → 60.098.560 bayt. Aynı BIOS rotasında Terminal `mem` uygulama yığını iki sürümde de 11 MB gösterdi (tam sayı, tepe/kaçak ölçümü değil).

Fare bırakılmasından (35,31) pikselinde ilk belirgin renk değişimine kadar duvar saati; QMP ekran aktarımı + yaklaşık 25 ms sorgu beklemesi dahil. Son iki karşılaştırmada sıra ters çevrildi. Üç turda ilk Pond girişi önceki → yeni 365 → 655 ms, ardından iki sıcak giriş medyanı 196 → 208 ms. Ayrı yedi turda ilk giriş 388 → 406 ms, sonraki altı giriş medyanı **212 → 224,5 ms**, yedi geri dönüş medyanı **92 → 95 ms**. Bir ara derleme çiftinde ilk giriş 378 → 370 ms, sonraki iki giriş medyanı 178,5 → 215,5 ms idi. Isınmış yeni örneklerde küçük bir gecikme yönü ve ilk girişte bir yüksek örnek var. Tam animasyon, FPS veya yerel donanım ölçümü değil; regresyonsuzluk kanıtlanmadı. Sıradaki denetim: [D-05](TASKS.md) kapsamında hizmet sürelerini uyarlama, sahne üretimi ve framebuffer aktarımı olarak ayırmak.

**Denenmeyenler:** Gerçek cihaz, VirtualBox, normal ISO üzerinden kurulum, gerçek yükseltme, parola doğrulaması, tüm uygulama ve erişilebilirlik ayarı kombinasyonları, uzun süreli bellek/CPU ve 1440p kare süresi profili. Görsel test mevcut iki kabuk ve belirtilen yüzeylerle sınırlıdır.

## 13 Aralık 2026 · Pond Interface, yerel çalışma

**Taban:** [`7105772`](https://github.com/Mustafa-Kayra/Arctian-OS/commit/71057725c53c9e80d4abe8c8107405a973915613), #14 sonrası. [Kullanım, port sınırları ve lisanslar](POND.md). Etiket, yayın, `version.json`, kernel, bootloader, ASI ve AFS biçimi değişmedi.

**Derleme:** Kod farkı temiz tabana uygulanarak Debian x86_64 GCC 13.3.0 ile `make -j7 debug` ve ardından `make -j7 pack` geçti. Debug çıktısı ikinci komuttan önce ayrıldı. Önceden var olan Terminal `memmove` / `memcpy` bildirim uyarıları sürüyor. GCC 14 bu görevde denenmedi. Değişen C dosyaları host derleme tanımlarıyla `-fsyntax-only` kontrolden geçti; bu, Linux host bağlantısı veya çalıştırması değildir.

**Gerçek etkileşim:** QEMU 10.0.13 TCG, CPU max, 4 vCPU, 1024 MiB, standart VGA/BGA 1280×720, ağ kapalı; fare/klavye girdisi ve görüntüler QMP üzerinden. Bu koşularda seri günlüklerde panic/fatal görülmedi.

| Ortam | Beklenen ve görülen |
|---|---|
| UEFI / OVMF, `q35`, disksiz debug ISO | Varsayılan Arctian'dan Ayarlar üzerinden Pond'a geçildi. Geçici tercih uyarısı görüldü. Win → `term` → Enter ile Terminal açıldı ve `echo pond` çıktı verdi. Minimap ile pencere 1 → 2 taşındı, odaklandı ve 1'e geri alındı. Bildirim merkezi açıldı. Açık Ayarlar'dan Arctian'a dönüldü; aynı Terminal geçmişinde `echo arctian` çıktı verdi. |
| SeaBIOS, `pc`, disksiz debug ISO | Arctian'dan Pond'a geçildi. Ağ paneli, hızlı ayarlar, takvim, daraltma, sağ tık menüsü, başlatıcının fare yolu, Esc ve güç diyaloğu açılışı sınandı. |
| SeaBIOS, `pc`, normal `make pack` imajı | Atılabilir 256 MiB AFS kopyasında yeni yerel hesap ve ilk kurulum Arctian ile başladı. Temalar'da Tab + Enter ile Pond seçildi. Kilit açılınca küçültülmüş pencere küçültülmüş kaldı. Aynı diskin ikinci açılışında geç açılış işareti, Pond oturum ekranı ve masaüstü; Arctian seçildikten sonraki üçüncü açılışta varsayılan oturum ekranı ve masaüstü görüldü. |

**Parolalı oturum:** İkinci, atılabilir bir imajda ayrı test hesabı kullanıldı. Hatalı giriş «Parola hatalı» ile reddedildi, doğru giriş oturumu açtı. İlk denemede Enter bırakma olayı başlatıcıya taşındı. Bunu önlemek için Pond başlangıcında basılı tuşun bırakılması beklenir. Yeniden denemede doğru girişten sonra başlatıcı kapalı kaldı. Kimlik doğrulayan kod değiştirilmedi.

**Ayrı tercih kontrolü:** Gerçek `auth.c`, ayarlar, Pond seçim mantığı ve LVGL biçimlendirmesiyle, ASI dosya sistemi bağlanmadan iki sentetik hesabın anahtarları, eksik ve geçersiz değerler, ayrı vurgu/uygulama teması ve yazılamayan depolama durumu sınandı. Bu birim kontrolü diskten açılışın yerine sayılmadı.

**Maliyet (Enter bırakma düzeltmesinden önce):** Normal AFS üzerinde üç ardışık gidiş-dönüşte, QMP fare bırakma komutundan (27,183) pikselinin beklenen çubuk/duvar kâğıdı rengine gelmesine kadar geçen süre: Pond **546 / 374 / 413 ms**; Arctian **79 / 107 / 70 ms**. Medyanlar 413 ve 79 ms. Ana makine saati, 25 ms örnekleme beklemesi ve QMP görüntü alma maliyeti dahildir; fiziksel cihaz, FPS veya tüm animasyonun bitiş ölçümü değildir. Debug `desktop.bin` 7.681.072 → 7.705.648 bayt (+24.576). Özel duvar kâğıdı yoksa ek XRGB yüzeyi 1280×720'de 3.686.400 bayt; toplam bellek tüketimi ölçülmedi.

**Sınırlar:** Erken BIOS/UEFI veya disk açma teması yok. Fiziksel cihaz/VirtualBox, gerçek ağ ve ses çıkışı, çoklu monitör, OTA yükseltme, zorlanmış bellek tükenmesi, tüm DPI ve ekran boyutları doğrulanmadı. Bu testler yeni bir ISO sürümü yayımlandığı anlamına gelmez.

## 13 Aralık 2026 · Debug önizlemesi ve çift ISO yayın akışı

**Kaynak:** [`main@b9e4124`](https://github.com/Mustafa-Kayra/Arctian-OS/commit/b9e412444db55042d59b34e466180c078f9bd8ac), #13 sonrası. İşletim sistemi, Makefile ve sürüm değiştirilmedi. [Yayın akışındaki](../../.github/workflows/release.yml) yerel doğrulama ile GitHub’da yayın yapmak farklı işlemlerdir.

- **Tek seferlik özel önizleme:** GCC 13.3.0, `ARCTIAN_REQUIRE_UEFI=1 make -j6 debug`. ISO 60.164.096 bayt; SHA-256 `e341666ef5eb6f81f5fa1e69e1bda70b5fa84d2bc15b9b68304abe2f55d44fff`. ZIP açılarak özgün ISO ile karşılaştırıldı. Sistem Tanılama tabanda; ayrı Store filtre yaması ve ek WLF paketleri dahil değil. Kurulum ve hesap ekranı atlandığından gerçek veri bağlamadan sanal makinede dene.
- **Eski yayın zinciri:** `v*` etiketi zaten iki ISO amaçlıyordu. Ancak depoda olmayan `tools/build_office.sh` ilk derlemeyi, `tools/make_update.py` ise sonraki paketleme adımını engelliyordu. Yalnız ISO adımları ayrı denendi: `make debug` tüm ağacı temizlemez; `build/arctian.iso` üzerine yazıp `arctian-debug.iso` kopyası çıkarır. Sonraki `make pack` normal ISO’yu ve bu koşuda en yeni nesneleri üretti. Zaman damgası güvenilir bir seçim sözleşmesi değil.
- **Yeni akışın yerel denemesi:** Debian GCC 13.3.0 ile iş akışındaki `make pack` ve ayrı temiz kopyada `make debug` çalıştı. Terminaldeki iki eski GCC uyarısı sürüyor. İki ISO’da El Torito BIOS/UEFI girişleri, kurulum modülünün doğru sürümü ve `SHA256SUMS.txt` kontrol edildi. Bu ikinci derlemenin özeti, ayrı saatte üretilen özel önizlemeyle aynı olmak zorunda değil.
- **QEMU 10.0.13 TCG:** 4 vCPU, 1024 MiB, ağ ve hedef disk yok. SeaBIOS `pc` ve OVMF `q35` altında normal ISO doğru MBR/GPT seçicisine, debug ISO 1280×720 masaüstüne ulaştı (4/4). Özel önizleme de her iki firmware ile ayrıca açıldı. Geçişten 4 ve 10 saniye sonra ekran görüntüleri kontrol edildi; gözlemde panik yok. Bunlar yerel testlerdir; iş akışı her etikette QEMU başlatmaz.
- **Doğrulama:** actionlint 1.7.12, `bash -n` ve yerel yayın simülasyonu geçti. Yanlış sürüm, eksik debug, bozuk dosya, taşınmış etiket, API hatası ve mevcut sürüm/taslak reddedildi. Arctian’ın kendi okuyucusu depodaki imzalı test manifestosunu kabul edip imzasız ve yanlış sürüm girdilerini reddetti. Office/OTA yokluğu çıktıda açıklandı. Yeni imza üretilmedi; gerçek anahtar, canlı GitHub Actions, yayın API’sine yazma, VirtualBox, fiziksel donanım ve kurulum sınanmadı.

## #13 öncesi doğrulamalar

**13 Aralık 2026 · [taban `bff8966`](https://github.com/Mustafa-Kayra/Arctian-OS/commit/bff8966293c6ca5d1472abc98ffc386b02ef04bd), #10 (`49bc088`, #9’u içerir) ve #11 (`cdb76e6`).** Altı ortak belge içeriklerine göre birleştirildi. #10’un kök Makefile ve iki başlık değişikliği aynen korundu.

**Sonuç:** Bağımsız sistem Debian GCC 13.3 ile derlendi. Normal ISO, BIOS ve UEFI’de disk seçicisine ulaştı. **GCC 14.2’de paketleme hâlâ başarısız.** Ubuntu’daki eski `__*_chk` bağlama sorunu ile ortak terminaldeki eksik C bildirimleri farklı hatalardır. Önceki bir koşunun masaüstü görüntüsü veya bir Ring-3 başarı satırı tek başına sürüm kabulü değildir.

## 13 Aralık · birleşik kaynağın doğrulaması

İki temiz kaynak kopyasının kodu aynı; yalnız belgeler sonradan uzlaştırıldı. Debian x86_64, NASM 2.16.03, GNU ld 2.44, xorriso 1.5.6. Derleyici uyarısı veya güvenlik denetimi bastırılmadı.

| Deneme | Gözlem ve sınır |
|---|---|
| GCC 13.3.0, `CC=x86_64-linux-gnu-gcc-13`; `make -j6 efi && make -j6 pack` | Çıkış 0. Terminaldeki iki bildirim uyarısı sürüyor. 60.217.344 bayt ISO ve 256 MiB IMG. BIOS ve UEFI El Torito girdileri görüldü. Slot B: `32832 + 5556 + 15004 = 53392`, 12.144 sektör boş. |
| Bağlama ve başlıklar | `nm -u`: `main_kernel.elf`, `install.elf`, `kernel_plus.elf`, `desktop.elf` içinde çözümlenmemiş sembol yok. `libmbedtls.a` içinde `__*_chk` referansı yok. `ath9k.d` yerel `include/freestanding/string.h` yolunu gösterdi. |
| QEMU 10.0.13 TCG, `-cpu max -smp 4 -m 1024M -net none`, yalnız ISO | SeaBIOS `pc` → `12SLK`; OVMF 4M `q35` → `ARCTIAN-UEFI-JUMP: ebs=OK`. İkisinde de sırayla `[mk] start`, `[inst] fb active=1`, `[inst] disks=0` ve `[inst] picker ready`. Sonraki beş saniyede seri günlükte panik veya ölümcül hata yok. Hedef disk bağlanmadı. |
| GCC 14.2.0, ayrı temiz ağaç | `make -j4 efi` geçti, `make -j4 pack` çıkış 2. [Terminal](../../desktop/apps/terminal/main.c) satır 70 `memmove` ve 3383 `memcpy` bildirimlerini görmüyor. #10’un arama yolu, başlığı içermeyen çeviri birimini düzeltmiyor. |
| Belge bağlantıları | CI’ın taradığı sekiz dosyada tek bozuk yerel bağlantı yine README → `tools/sig_keygen.py`. CI alt dizinleri taramadığı için altı bağlam dosyasının yerel bağlantıları ayrıca kontrol edildi. |

Bu koşudaki normal ISO SHA-256: `cb4b858ec1e4f988e4262b588d31204e3e14889756d67e2dab25347614c95a13`. UEFI’de salt okunur CODE ve geçici VARS kullanıldı. İmajların ve firmware şablonlarının özetleri değişmedi. Bu entegrasyonda debug masaüstü, kurulum, yeniden açılış, eski SMP/izolasyon/UEFI betikleri, fiziksel donanım, GitHub Actions ve imzalı yayın yeniden çalıştırılmadı.

### Önceki ayrı geliştirmeler

- **Sistem Tanılama (#12) tabana girdi.** `desktop/apps/settings/main.c`, `include/arctian/asi.h` ve `kernel_plus/init.c`. Daha önce GCC 13.3 debug ISO ile Ayarlar’da gözlenen değerler: BIOS → 4 CPU, 1024 MiB, BGA, PC speaker; UEFI → 4 CPU, 1022 MiB, BGA, PC speaker; başka bir UEFI profili → 2 CPU, 1534 MiB, VirtIO-GPU 2D ve Intel HDA. RAM, sanal makineye ayrılan miktar yerine VMM’nin gördüğü değerdir. Bunlar bu entegrasyonun disk seçicisi testleri değildir.
- **GCC 14 terminal düzeltmesi ve `make test-boot` ayrı teslim edildi.** Önceki yerel yama terminale `<string.h>` ekliyor; `Makefile`, `desktop/main.c` ve `tests/boot/` ile normal ISO’da seçici, debug ISO’da ilk kare ve sonrasında panik kontrolü yapıyordu. GCC 14.2’de BIOS/UEFI × normal/debug dört koşu o yama ile geçti. Yama ne `bff8966` içinde ne de #9–11 birleşiminde bulunuyor. #10’dan sonra yeniden uygulanıp sınanmalı.

## 12 Aralık · Ubuntu 24.04 kanıtları (#9 ve #10)

Bu bölüm iki farklı revizyonun özgün ölçümlerini saklar. Bunlar yukarıdaki Debian entegrasyon denemesi değildir.

### #10 ile yerel başlıklar eklendikten sonra

Üst düzey [Makefile](../../Makefile), yerel C derlemesine `include/freestanding` arama yolunu ekler. [`string.h`](../../include/freestanding/string.h) ve [`stdio.h`](../../include/freestanding/stdio.h), Arctian'ın zaten sağladığı işlevleri bildirir. Derleyici ve mbedTLS böylece bu iki başlık için host glibc'nin `__*_chk` sarmalayıcılarına bağlanmaz. Derleme dizini anahtarı yeni arama yolunu içerir; eski nesneler yeniden kullanılmaz. Linux host Makefile'ı, SDK, çalışma zamanı, ABI, testler ve CI değişmedi.

- Ubuntu 24.04 / GCC 13.3.0: temiz `make -j4 efi && make -j4 pack` özel bayrak olmadan geçti. ISO 60.180.480 bayt. `xorriso` BIOS ve UEFI girdilerini gösterdi. CI hesabında Slot B 53.432. sektörde bitiyor; 12.104 sektör boş. Bu, OTA geri dönüş testi değil.
- Bu ISO, QEMU'da BIOS/i440FX ve UEFI/Q35 (OVMF pflash) ile `[inst] picker ready` noktasına ulaştı. `make test-uefi </dev/null` geçti; seri logda `ebs=OK`, `[mk] start` ve erken VMM öz-testleri görüldü. Hedef disk eklenmedi; kurulum ve yeniden açılış bu testin parçası değildi.
- `nm -u` dört yerel ELF'te çözümlenmemiş sembol, mbedTLS arşivinde ise glibc `__*_chk` referansı bulmadı. İlk incelemedeki teşhis imajıyla karşılaştırıldığında dört ELF'in global sembol adları ve türleri değişmedi. Linux host derleme komutlarına yeni başlık yolu girmedi; host GCC'nin fortification seviyesi değişmedi.
- Ek teşhis bayrağı olmadan `make test-smp </dev/null` yine beklenen debug satırı olmadığı için kaldı; `AP online=3/3`, LAPIC tick'leri, ilerleyen sayaçlar ve masaüstüne geçiş işareti görüldü. İzolasyon imajı Ring-3 WLF öz-testini geçti, sonra bilinen `panic: Debug` durumunu yeniden gösterdi. Bunlar bu derleme düzeltmesinin kapsamı dışında kalan ayrı kabul sorunlarıdır.
- Terminalde `memcpy` ve `memmove` için önceden var olan bildirim uyarıları sürüyor. Bu çalışmanın kapsamı varsayılan yerel derlemenin bağlama hatası.

### #9 ilk incelemesi · `28b0cab`, başlık düzeltmesinden önce

Ubuntu 24.04 x86-64, GCC 13.3.0, binutils 2.42, QEMU 8.2.2. Derlemeler kaynak revizyonunun ayrı `git archive` kopyalarında yapıldı. Host araçları CI listesinden, `sfdisk` için ayrıca `fdisk` paketinden sağlandı. Aşağıdakiler yerel sonuçlardır; GitHub Actions sonucu değildir.

| Durum | Deney ve kanıt | Sınır |
|---|---|---|
| Geçti | `CC="ccache gcc" make -j4 efi` → `build/uefi/BOOTX64.EFI`. `main_kernel` ve `desktop` ayrı hedefleri de bağlandı. | Tüm sistemin derlendiği anlamına gelmez. |
| Başarısız | Aynı ortamda `make -j4 pack`: `Makefile:436` içinde `kernel_plus.elf` bağlanırken `__memcpy_chk`, `__memset_chk`, `__snprintf_chk` vb. çözümlenemedi. | ISO oluşmadan durdu. |
| Kontrollü deney geçti | Temiz ayrı kopyada `CC="ccache gcc" EXTRA_CFLAGS=-U_FORTIFY_SOURCE ARCTIAN_REQUIRE_UEFI=1 make -j4 pack` → IMG ve 60.184.576 baytlık ISO. `xorriso` iki El Torito girdisi (BIOS, UEFI) gördü. CI hesabıyla Slot B sonu 53.440, kalan 12.096 sektör. | Bu bayrak yalnızca teşhis içindi. O revizyonda varsayılan derleme düzelmedi. Slot alanı OTA testi değildir. |
| Tekrarda geçti | İlk `make test-uefi` boş seri logla kaldı. `make test-uefi </dev/null` aynı tek dosyalı OVMF ile geçti. Ham logda `ARCTIAN-UEFI-OK`, `ebs=OK` ve `[mk] start` var. | Test yalnız ilk işareti zorunlu tutuyor; [loader.c](../../boot/uefi/loader.c) onu `uefi_boot_kernel()` öncesi basıyor. |
| Kurulum ekranına ulaştı | Kontrol ISO'su BIOS (`-machine pc`) ve UEFI (Q35, OVMF CODE/VARS pflash) ile `[inst] picker ready` noktasına ulaştı. UEFI test ESP'siyle de ELF yükleme, `ExitBootServices`, çekirdek başlangıcı ve iki VMM `OK` işareti görüldü. | BIOS/Q35 kısa denemesi `[mk] media init` noktasında kaldı; uzatılmış deneme iptal edildi. ISO'da hedef disk yoktu; kurulum, yeniden başlatma ve Dual-Boot denenmedi. |
| SMP betiği kaldı; teşhis imajında AP görevleri doğrulandı | `EXTRA_CFLAGS=-U_FORTIFY_SOURCE make test-smp </dev/null`: `AP online=3/3`, üç AP'de LAPIC tick ve ilerleyen sayaçlar; istenen `gorev devraldi` satırı yok. Ayrı `pack SELFTEST=1` derlemesine `-DARCTIAN_SCHED_DEBUG` eklenince QEMU'da `cpu1: izleyici`, `cpu2: sayac1`, `cpu3: sayac2` görev devralmaları ve masaüstüne geçiş kaydedildi. | Betik yalnız `SELFTEST=1` ekliyor; [sched.c](../../kernel_plus/system/sched.c) bu satırı sadece `ARCTIAN_SCHED_DEBUG` ile basıyor. Bayraklı ölçüm varsayılan betiğin geçtiği anlamına gelmez. |
| WLF betiği geçti; konuk daha sonra panik verdi | `EXTRA_CFLAGS=-U_FORTIFY_SOURCE make test-isolation </dev/null`: `izole wlf ring3 ok`, `izolasyon selftest GECTI` ve sıfır çıkış kodu görüldü. Sonraki senkronizasyon öz-testinde `panic: Debug`; masaüstüne geçiş işareti yok. | [Betik](../../tests/isolation/run.sh) masaüstü işaretinin yokluğunu yalnız uyarı sayıyor. Paniğin kök nedeni belirlenmedi. WLF duman testi tam açılış veya kapsamlı izolasyon denetimi değildir. |
| Yalnız derlendi | `sh sdk/build.sh --check` geçti. `bash sdk/toolchain/build-toolchain.sh` ile ayrı sysroot, ardından `bash sdk/toolchain/arctian-cc` ve `bash sdk/toolchain/arctian-cxx` ile `tests/posix/exec_helper.c` ve `test_suite.cpp` `-O2` kullanılarak static PIE ELF64 üretildi. | Konuk içinde çalıştırılmadı. `f85ffb0` mesajındaki 23/23 bugünün sonucu değil. Sarmalayıcıların Git modu `100644`; [kılavuzdaki](../derleme.md) doğrudan çağrı yerine burada Bash kullanıldı. |
| Portta ilk kare doğrulandı | `make -j4 -C linux/desktop-host` → `arctian-desktop` ve `wltoy`. Varsayılan `shot` hedefi gözlemde 300 kareye ulaşmadı ve durduruldu. Ayrı `arctian-desktop --headless --shot … --shot-after 2` koşusu, özel bir `XDG_RUNTIME_DIR` ile Wayland soketini başlattı ve 1280×720 BMP üretti; duvar kâğıdı, simgeler ve dock görüldü. | SDL2 headless kontrolü. Wayland istemcisi, klavye girdisi, DRM, systemd ve Debian ISO denenmedi. |
| Başarısız | `make test-net` → `tests/net/run.sh yok (S4)`. | Ağ davranışını ölçmeden duruyor. `NET_TEST=1` ayrı bir açılış seçeneği. |

### Derleme hatasının ayrıştırılması

`Makefile` freestanding, `-nostdlib` ve `-O2` kullanıyor. Bu Ubuntu GCC'siyle `gcc -ffreestanding -nostdlib -O2 -dM -E -include string.h - </dev/null` çıktısı `_FORTIFY_SOURCE 3` ve `__USE_FORTIFY_LEVEL 3`. Örneğin `ath9k.c` host `<string.h>` başlığını alıyor; `nm -u` ile `ath9k.o` içinde `__memcpy_chk` ve `__memset_chk` görüldü. Kontrolde aynı nesne normal `memcpy` ve `memset` istiyor ve link tamamlanıyor. Sorun bu ortamda host başlıklarıyla freestanding çalışma zamanının uyuşmaması; paketleyici çalışmadan ortaya çıkıyor. Güvenlik kontrollerini genel olarak kapatmak veya sahte semboller eklemek bir çözüm kararı değildir.

## 12 Aralık · Debian ilk incelemesi (#11)

Aşağıdaki 1–5. bölümlerin kaynak tabanı [`28b0cab`](https://github.com/Mustafa-Kayra/Arctian-OS/commit/28b0cab144e3aae8982d9a3fd2a27c1ea9703118). İki ortamdaki UEFI, izolasyon ve Linux host sonuçları farklı koşulara aittir. Ubuntu’da çalışan bir bağımlılık Debian’da eksik olabilir. İlk çalışma sırasında kod değiştirilmedi.

### Dayanak ve yöntem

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

## 2. Derleme ve test sonuçları · Debian, `28b0cab`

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
| CI / yayımlama zinciri | [CI](../../.github/workflows/ci.yml) bağlantı kontrolüyle aynı sekiz dosyada tek kırık yerel bağlantı: README → `tools/sig_keygen.py`. O revizyondaki release akışı ağaçta olmayan `tools/build_office.sh` ve `tools/make_update.py` araçlarını çağırıyor. | Bunlar statik olarak saptanan engellerdir. GitHub Actions veya imzalı yayın çalıştırılmadı. |

### Ek kaynak karşılaştırmaları (#9)

- [1.1 durum defteri](../1.0-durum.md) ve [0.7 hata arşivi](../bilinen-hatalar.md) tarihsel kayıtlardır. `posix_syscall.c` içinde `NR_uname` hâlâ `1.0.0` ve `Arctian OS 1.0` döndürüyor. ABI ve ürün sürümü arasındaki ilişki açık değil.
- `blk_ahci.c` içinde 256 PRDT girdisi var; eski tabloda 64. `virtio_net.c` batch değeri 64. Bu sabitler performans ölçümü değildir. AFS eşikleri ve Wayland hasar aktarımı için [bağımlılık haritasına](ARCHITECTURE.md) bak.
- DuckStore ve `terminal_r3.c` katalogları `withermen/Arctian-OS` adresini kullanıyor; bu çatalda yayın sahipliği varsayılmamalı. Yerel Firefox başlatıcısında içerik, GMP ve RDD sandbox korumaları sınırlı; Ring-3 bunların yerine geçmez. Porttaki `scripts/test-launcher.py` süreç sayısını denetler; pencere etkileşimini değil.
- `eb17b17` ile üç araç silindi; `7746f16` sonrasında release iş akışı silinen Office ve OTA araçlarını çağırıyor. [İmza kaynağındaki](../../desktop/sig.c) `ARCTIAN_07_TEST` test malzemesi ile WLF/OTA yayın güven köklerinin ayrılığı doğrulanmadı. Yayından önce kontrol edilmeli; gerekirse yenileme ve geçiş için ayrı karar alınmalı. Anahtar değeri bu kayda alınmadı.

## 4. Kalan doğrulama sınırı

- **Kısmen doğrulandı:** VMM’nin açılış koruma/muhasebe kontrolleri, dört sanal CPU’da AP başlangıcı, örnek native WLF, AFS temel izinleri, QEMU BGA ekranı ve LVGL masaüstünün ilk görüntüsü. Ölçülen grafik yolunda BGA etkin, ses tarafında PC speaker seçildi.
- **Kaynakta uygulama var, kapsamı açık:** `PT_INTERP`, sinyaller, `mmap`, ELF önbelleği, `fsync`, AFS v7 journal, sekiz ses yuvası, Shield/izin kapısı ve güncelleme doğrulaması. `posix_syscall.c` içinde desteklenmeyen çağrılar için `-ENOSYS`, `NR_rseq` ve `NR_set_robust_list` için yalnız başarı döndüren dallar var. Tam POSIX/Linux uyumluluğu iddia edilemez.
- **Doğrulanmadı:** Gerçek diske/dual-boot kurulum, güç kaybında AFS kurtarma, OTA güncelleme/geri dönüş, kapsamlı POSIX C++ paketi, Firefox ve Wayland etkileşimi, fiziksel GPU/Wi-Fi/xHCI/ses, gerçek ağ/TLS ve 60 FPS. Hiçbirine bu raporda başarı verilmedi.

## 5. Aynı denemeyi yeniden kurma · Debian, `28b0cab`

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
