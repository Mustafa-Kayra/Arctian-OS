# Arctian OS görev listesi

**12 Aralık 2026 · `28b0cab`.** Aşağıdaki bekleyen işler, [teknik rapordan](PROJECT_STATE.md) çıkarılan önerilerdir; kod değiştirme yetkisi değildir.

## Tamamlandı

- [x] **I-01 · Proje envanteri.** Uzak HEAD, çalışma durumu ve geçmiş doğrulandı. Eski belgeler ile geçerli derleme hedefleri ve paylaşılan arayüzler karşılaştırıldı.
- [x] **I-02 · Bağımsız hedefin ilk doğrulaması.** GCC 14 ve 13 sonuçları ayrıldı. Normal ISO’da iki firmware yolu için disk seçici, debug ISO’da iki masaüstü görüntüsü doğrulandı.
- [x] **I-03 · Test ve SDK kontrolü.** SMP, izolasyon, UEFI, ağ, imza, paket içeriği ve Linux host engelleri ayrı raporlandı. Başarısız bir testin incelenmiş olması hatanın giderildiği anlamına gelmez.
- [x] **I-04 · Kalıcı bağlam.** Kök `AGENTS.md` ile `docs/ai/` altındaki beş dosya hazırlandı. Eski kılavuzlar ve kaynak kod korunuyor.

## Devam eden

Aktif kod değişikliği yok. İlk aşama belge teslimiyle kapanır.

## Bekleyen işler ve kabul koşulları

| Sıra | İş ve ilk bakılacak yer | Tamamlandı sayılması için |
|---|---|---|
| P0-1 | **GCC 14 paket derlemesi.** `desktop/apps/terminal/main.c:70,3383`, `lib/crt.c` ve ortak başlıkları iki hedefte incele. | Temiz GCC 13 ve 14 derlemelerinde iki örtük bildirim tanısı yok; bastırma bayrağı kullanılmıyor. Paketleme, El Torito girdileri ve iki firmware açılışı kontrol edilmiş. Linux host bağımlılıkları sağlandığında ortak terminal de yeniden derlenmiş. |
| P0-2 | **Öz-testli açılış paniği.** `DEBUG`, `SELFTEST`, `WFL_SELFTEST` ayarlarını ve CPU profilini ayrı değişkenler olarak karşılaştır. Kapsam: `kernel_plus/init.c`, `main_kernel/wlf_user.c`, scheduler ve ilgili testler. | İlk bozulan aşama ve kök neden kanıtlı. Normal ve öz-testli açılışlar tekrarlı koşularda beklenen son duruma ulaşıyor; sonradan gelen panik test başarısı sayılmıyor. |
| P0-3 | **SMP kabul ölçütü.** `tests/smp/run.sh` ile `kernel_plus/system/sched.c:1102` arasındaki tanısal bayrak uyuşmazlığını çöz. | Stok `make test-smp` AP üzerinde gerçek görev yürütmeyi ve sayaç ilerlemesini doğruluyor. Sadece işlemcilerin çevrimiçi olmasıyla geçmiyor; üretim günlüğüne sürekli tanılama eklenmiyor. |
| P1-1 | **Derleme ve yayın girdileri.** `tests/net/run.sh`, `tools/build_office.sh`, `tools/make_update.py` ile README’deki `tools/sig_keygen.py` referanslarını doğru kaynak veya desteklenen eşdeğerleriyle karşılaştır. | Gerçek ağ testi çağrılabilir. Yerel bağlantılar ve yayın iş akışının bağımlılık kontrolü temiz. Uygulama manifestosu ile ISO içeriği tutarlı. İmzalı yayın ayrıca izin ve güvenli anahtar yönetimi gerektirir. |
| P1-2 | **AFS doğrulaması.** `lib/afs.c`, `kernel_plus/system/caps.c`, `install/installer.c` ve `lib/media.c`. Salt okunur medya ile yazılabilir imajı ayır. | Yazılamayan ortam nedeni açık; yazılabilir denemede izin, paylaşım, yeniden bağlama ve journal kurtarma sonuçları ayrı. Kurulum sonrası veri doğrulaması yalnız atılabilir diskte yapılmış. |
| P1-3 | **BIOS q35 CD yolu.** `lib/media.c:media_init`, `lib/atapi.c` ve `lib/iso9660.c`. | Aynı ISO, belirlenmiş denetleyici ve süreyle `pc`/`q35` farkı açıklanmış. Desteklenen yapılandırma seçiciye ulaşıyor; desteklenmeyen durum sessiz başarı sayılmıyor. |
| P1-4 | **SDK ve grafik uygulama zinciri.** `sdk/toolchain/arctian-cc` çalıştırılabilirliği, musl sysroot, Wayland protokol kontrolü, `fetch.wlf`, BusyBox, katalog ve imzalı paketler. | Host protokol testi ve bağımsız sistemde POSIX test paketi ayrı sonuçlarla kaydedilmiş. Firefox için kurulum, ilk pencere, girdi ve kapanış sürümle birlikte doğrulanmış. |
| P2 | **Kapsamı genişlet.** Gerçek aygıt matrisi, OTA geri dönüşü, uzun SMP/AFS çalışması, kare süreleri, Linux portuna ait DRM/Wayland ve WLF uyumluluğu. | Her sonuçta hedef, cihaz/VM, sürüm, test, kanıt ve kalan sınır kayıtlı. Port planı için [mevcut yol haritasını](../migration/YOL-HARITASI.md) kullan. |

**Önerilen ilk geliştirme:** P0-1. Kullanıcı izin verene kadar yalnızca inceleme ve belgeler kapsamda. Bitirilen veya iptal edilen işi sırada bırakma; durum ve devir kaydını aynı görevde güncelle.
