# Arctian OS | Oturum devri

**13 Aralık 2026 · bağımsız Arctian OS 1.4.1 · [kaynak tabanı](https://github.com/Mustafa-Kayra/Arctian-OS/commit/71057725c53c9e80d4abe8c8107405a973915613)**

Sistem Tanılama (#12) tabanda. #9 (`32fd522`) → #10 (`49bc088`) ve #11 (`cdb76e6`) ayrı geçmişlerden aynı altı belgeyi getirdi. #13 bu üç çalışmayı birleştirdi. GitHub’daki güncel durumu eski bir devir notundan çıkarma. Türkçe konuş, kod adlarını koru.

## Son yerel çalışma: Pond önizlemesi, tanılama raporu ve PR açılış matrisi

Taban commit yukarıdaki `7105772`. Yeni yerel birleşik yama doğrudan bu tabana uygulanır. **Yalnız** önceki Pond + UI Polish ağacı `53608b7632df3c24b48334d1f244d84c2eb0109d` zaten varsa bu turdaki artımlı yamayı kullan. Bunlar alternatif yollar. İncelenen kod ağacı (son belge güncellemesinden önce) `81329101fb740e9274f85b7fae5e109ea51d6516`. Hiçbiri yeni bir uzak commit değildir. Ayrı Store filtresi bu teslimde yok.

- Açılış: `.github/workflows/boot.yml`, `Makefile`, `tests/boot/`, `desktop/main.c`, `desktop/apps/terminal/main.c`. [Komutlar ve beklenen hedefler](../../tests/boot/README.md).
- Tanılama: `desktop/apps/settings/main.c`, `tests/diagnostics/check_report.py`. Yeni testte yalnız atılabilir AFS kullan. Kombine testte üç ayrı rapor vardı; Win → term → Enter yeni rapor oluşturmamalı.
- Görsellik ve odak: `desktop/` altında `startmenu.c`, `dsk.h`, `launch.c`, `main.c`, `welcome.c`, `pond.c`, `pond.h`, `pond_scene.c`, `apps/browser/app.json`, Ayarlar ve Terminal. [K-12 ve K-13](DECISIONS.md), [Pond kullanımı](POND.md). Belgeler: CHANGELOG ve bu dizindeki POND, ARCHITECTURE, DECISIONS, TASKS, HANDOFF, PROJECT_STATE.
- [Yerel test kaydı ve sınırları](PROJECT_STATE.md). Özel debug ISO'da otomatik oturum var. Normal disk, kurulum, yayın ve CI koşularının yerine geçmez.

## Önceki yerel çalışma: iki kabukta tipografi ve yerleşim

`7105772` ile önceki Pond ağacını (`b5f33952e56982a342b0bb8160557d466aeb2383`, **tree**, commit değil) karıştırma. Birleşik fark Pond'u da içerir; mevcut Pond ağacı için yalnız artımlı fark yeterlidir. İki yamayı üst üste uygulama. O aşamada ayrı Store ve boot testi kapsam dışıydı. Arctian varsayılan kalır.

- [Tipografi notu](TYPOGRAPHY.md), [K-11](DECISIONS.md) ve [ölçümler](PROJECT_STATE.md) ile başla. Üretim girdileri `design/font/newsreader/`, isteğe bağlı üretici `tools/prepare_newsreader.py`, gömme kuralları kök ve host Makefile'larıdır.
- Kod: `desktop/typography.{c,h}`, `theme/adl_wolf.c`, `startmenu.c`, `taskbar.c`, `desktop_icons.c`, `pond.c`, `pond_scene.c`, `dsk.h`, `dsk_state.c`, `apps/settings/main.c`, `clock.c`, `quickctl.c`, `network_panel.c`, `power.c`. Belgeler: CHANGELOG ve docs/ai. Başka kod eklemeden önce [D-05](TASKS.md) sınırlarına bak.
- İlk tekrar: Win → Tab → Esc, tema değişimi, Minimap sürükleme ve açık Terminal'de gönderilmemiş komut. Salt ISO değişikliği kalıcı kılmaz. Yalnız atılabilir sanal AFS kopyası kullan.

## Önceki yerel çalışma: Pond Interface

Tabanda #14 var. Bu teslim yeni sürüm, etiket veya yayın değildir. [Kullanım ve lisanslar](POND.md), [sonuçlar](PROJECT_STATE.md), [K-10](DECISIONS.md).

- `desktop/pond.c`, `pond.h`, `pond_scene.c`, `pond_notice.h`: düzen, kullanıcı tercihi, çizim ve tam lisans.
- `desktop/apps/settings/main.c`, `desktop/settings.c`: Temalar kutucukları, kaydetme ve geçici tercih bildirimi.
- `desktop/` altında `dsk.h`, `main.c`, `windows.c`, `startmenu.c`, `shell_api.c`, `desktop_icons.c`: mevcut pencere kayıtları, klavye grupları, uygulama açma, kilit dönüşü ve bildirimler.
- Aynı dizinde `clock.c`, `network_panel.c`, `power.c`, `quickctl.c`, `wallpaper.c`, `lock.c`: görsel uyarlamalar. Ek olarak `CHANGELOG.md` ve `docs/ai/` güncellendi.

## İlk iki dakika

```sh
git status --short --branch
git rev-parse HEAD
git log -n 10 --oneline --decorate
git diff --stat
git diff --cached --stat
```

Önce [AGENTS.md](../../AGENTS.md), sonra [teknik durum](PROJECT_STATE.md), [görevler](TASKS.md), [kararlar](DECISIONS.md) ve [bağımlılık haritasını](ARCHITECTURE.md) oku. Son inceleme tabanı `71057725c53c9e80d4abe8c8107405a973915613`. Yeni HEAD varsa önce `git diff --stat 7105772..HEAD` ile ilgili farkları bul. Taban nesnesi yoksa geçmişi doğrula; eski satır numaralarına güvenme.

## Teslim kapsamı

| Dosya | Neyi güncel tutar? |
|---|---|
| `AGENTS.md` | Geliştirme kuralları, oturum başlangıç ve bitiş adımları. |
| `docs/ai/ARCHITECTURE.md` | İki hedefin sınırları, modüller ve değişikliklerin etki alanı. |
| `docs/ai/PROJECT_STATE.md` | Teknik rapor, test ortamı, ölçümler, çelişkiler ve doğrulama sınırı. |
| `docs/ai/DECISIONS.md` | Talimat, gözlenen tasarım, gerekçe ve henüz verilmemiş karar ayrımı. |
| `docs/ai/TASKS.md` | İş sırası ve kabul ölçütleri. |
| `docs/ai/HANDOFF.md` | Bu oturumu bırakırken bilinmesi gerekenler ve ilk adım. |

Önceki #14 çalışması yalnız [release.yml](../../.github/workflows/release.yml) ve `docs/ai/{PROJECT_STATE,DECISIONS,TASKS,HANDOFF}.md` kapsamındadır. Önizleme ZIP’i ve ISO’lar depoya eklenmedi. İşletim sistemi kaynakları, mevcut kurulum yolu ve `version.json` aynı kaldı.

**Yayın devri:** `make debug` için yeni bir çalışma kopyası kullan; bu hedef normal `build/arctian.iso` yolunu da yazar. Yeni yayın akışı bu nedenle iki kopya kullanır. İlk yetkili sürümde [R-01](TASKS.md) ile iki ISO’yu ve ortak özeti denetle. İş akışı ancak onu içeren commit’e yeni ve eşleşen sürüm etiketi gönderildiğinde otomatik yayın yapar. Mevcut sürümleri geriye dönük değiştirme. Yerel test için etiket gerekmiyor.

## Devralanın bilmesi gerekenler

1. **Hedef:** Kök `make pack` bağımsız çekirdektir. `9786e43..28b0cab` aralığındaki sekiz commit Debian/Linux ağırlıklıdır; ortak terminali de değiştirdi. Portta Süper+F ile Firefox ESR başlatılması bağımsız Firefox kanıtı değildir.
2. **Derleme:** Her derleyici için temiz ayrı bir ağaç kullan. Ubuntu 24.04’teki GCC 13 bağlantı hatası #10’un başlıklarıyla çözülmüş; derleyici güvenlik ayarlarını değiştirme. Entegrasyonda Debian GCC 13.3 normal ISO, BIOS ve UEFI ile disk seçiciye ulaştı. GCC 14.2’deki Terminal bildirim hatası son yerel adayda düzeltildi.
3. **Yeniden deneme:** Ubuntu’da [CI bağımlılıklarına](../../.github/workflows/ci.yml) ek olarak `sfdisk` için `fdisk` gerekebilir. `make -j4 efi && make -j4 pack` sonrasında ISO kataloğunu ve seri günlüğü denetle. UEFI betiği erken bir yükleyici işaretiyle yetinir; `ebs=OK` ve `[mk] start` satırlarını ayrıca ara.
4. **Betikler:** QEMU kontrollerinde etkileşimsiz girdi (`</dev/null`), ağsız VM ve atılabilir imaj kullan. `test-isolation` ve `test-smp` aynı `build/arctian.img` yoluna yazar. Sabit `/tmp` kayıtları nedeniyle aynı betiğin farklı ağaçlardaki koşularını da sırayla çalıştır. SMP’de çevrimiçi AP ile görev devralmayı ayır; WLF başarı satırından sonra panik olup olmadığını denetle.
5. **Sınırlar:** İlk incelemede temiz ISO kökünde `.wlf` paketi yoktu. UEFI canlı medya ile yazılabilir imajda çok kullanıcılı test sonuçları farklıydı. Disk kurulumu, AFS kurtarma, OTA, imzalı dağıtım, kapsamlı POSIX, fiziksel donanım, gerçek ağ ve Firefox uçtan uca doğrulanmadı.

**Sıradaki adım:** Yetkili bir PR açıldığında [R-02](TASKS.md) için gerçek Actions koşusunda dört günlük ve görüntü çiftini doğrula. Bu kayıt push veya yayın izni değildir.
