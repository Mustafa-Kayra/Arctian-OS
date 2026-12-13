# Oturum devri — 12 Aralık 2026

## Kapsam ve durum

Kayra Mustafa ilk aşamada işletim sistemi kodunu değiştirmeden depoyu öğrenmemizi, kalıcı bağlamı kurmamızı ve teknik durum raporu sunmamızı istedi. İncelenen kaynak tabanı `main@28b0cab144e3aae8982d9a3fd2a27c1ea9703118`. İlk teslimat, aşağıdaki belgelerden oluşuyordu:

- [AGENTS.md](../../AGENTS.md): Oturum akışı ve değişiklik sınırları.
- [ARCHITECTURE.md](ARCHITECTURE.md): Önyükleme, uygulama ve donanım zincirleri; yerel sistem ve Debian portu ayrımı.
- [PROJECT_STATE.md](PROJECT_STATE.md): Geçmiş, kaynak karşılaştırmaları ve bu oturumun doğrulama kayıtları.
- [DECISIONS.md](DECISIONS.md): Kullanıcının koyduğu çalışma ilkeleri ve devralınan mimari sözleşmeler.
- [TASKS.md](TASKS.md): Bekleyen işler ve kabul ölçütleri.
- Bu dosya: İlk sonraki adım ve deneyleri yeniden üretmek için notlar.

İzleyen işte [Makefile](../../Makefile) ve [`include/freestanding`](../../include/freestanding) ile temiz yerel derleme düzeltildi. Kernel çalışma zamanı, testler, CI ve Debian portu değiştirilmedi. Bayraksız derleme sonucunu ve bilinen kabul testi sınırlarını [teknik durumdan](PROJECT_STATE.md) oku.

## Yeni oturumun ilk adımı

1. Kök `git status -sb`, `git log -10 --oneline --decorate` ve `git rev-parse HEAD` ile tabanı tazele. Yukarıdaki belgeleri oku; eski inceleme revizyonundan sonraki diff'i kontrol et.
2. Sonraki geliştirme görevi olarak SMP betiğinin gerçek görev çalıştırmasını bağımsız ölçmesini ve WLF sonrası senkronizasyon paniğinin araştırılmasını ayrı değişiklikler olarak ele al. SMP'de AP'nin çevrimiçi olması ile görev çalıştırması, izolasyonda Ring-3 çıkışı ile masaüstüne kadar sağlıklı açılış ayrı ölçümler.
3. Ağ, tam POSIX, yerel Firefox, portun canlı ISO'su, fiziksel aygıtlar, disk kurulumu, AFS ve OTA henüz kapsamlı doğrulanmadı. Önerilen sıra [TASKS.md](TASKS.md) içinde.

## Deneylerin yeniden üretimi

- Temiz `git archive` kopyası kullan. [CI bağımlılıkları](../../.github/workflows/ci.yml) yanında UEFI testindeki `sfdisk` için Ubuntu'da `fdisk` gerekebilir.
- Yerel derleme ölçümü `make -j4 efi && make -j4 pack`. Eski `-U_FORTIFY_SOURCE` teşhis bayrağı artık gerekli değil.
- QEMU betiklerini etkileşimsiz standart girdiyle (`</dev/null`) çalıştır; ilk denemelerin boş loglarını çekirdek hatası sayma. SMP ve izolasyon betikleri aynı `build/arctian.img` yoluna yazar ve `/tmp` altında sabit log adları kullanır; ayrı kopya kullan veya sırayla çalıştır. Aynı betiğin eşzamanlı iki koşusu için ayrı kopya yeterli değildir; sabit `/tmp` logu çakışır. UEFI testi yalnız loader işaretini zorunlu tutar; seri logdaki daha sonraki aşamaları ayrıca kontrol et.
- Bu ortamdaki `~/.capy/work/` logları ve test imajları scratch'tir; sonraki oturumda bulunacaklarını varsayma. Kalıcı sonuç kaydı [PROJECT_STATE.md](PROJECT_STATE.md).
