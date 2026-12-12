# Oturum devri — 12 Aralık 2026

## Kapsam ve durum

Kayra Mustafa ilk aşamada işletim sistemi kodunu değiştirmeden depoyu öğrenmemizi, kalıcı bağlamı kurmamızı ve teknik durum raporu sunmamızı istedi. İncelenen kaynak tabanı `main@28b0cab144e3aae8982d9a3fd2a27c1ea9703118`. Kaynak, test, Makefile ve workflow değişmedi. Teslimat yalnızca şu belgelerden oluşur:

- [AGENTS.md](../../AGENTS.md): Oturum akışı ve değişiklik sınırları.
- [ARCHITECTURE.md](ARCHITECTURE.md): Önyükleme, uygulama ve donanım zincirleri; yerel sistem ve Debian portu ayrımı.
- [PROJECT_STATE.md](PROJECT_STATE.md): Geçmiş, kaynak karşılaştırmaları ve bu oturumun doğrulama kayıtları.
- [DECISIONS.md](DECISIONS.md): Kullanıcının koyduğu çalışma ilkeleri ve devralınan mimari sözleşmeler.
- [TASKS.md](TASKS.md): Bekleyen işler ve kabul ölçütleri.
- Bu dosya: İlk sonraki adım ve deneyleri yeniden üretmek için notlar.

## Yeni oturumun ilk adımı

1. Kök `git status -sb`, `git log -10 --oneline --decorate` ve `git rev-parse HEAD` ile tabanı tazele. Yukarıdaki belgeleri oku; eski inceleme revizyonundan sonraki diff'i kontrol et.
2. İlk geliştirme görevi verilirse varsayılan `make pack` hatasından başla. Freestanding hedefin host libc başlıklarına bağımlılığını derleyici çıktısıyla doğrula; teşhis bayrağını veya sahte `__*_chk` sembollerini kalıcı çözüm sanma.
3. Derleme düzelince kabul testlerini normal bayraklarla çalıştır. SMP'de AP'nin çevrimiçi olması ile gerçek görev çalıştırması, izolasyonda Ring-3 çıkışı ile masaüstüne kadar sağlıklı açılış ayrı ölçümler. Ağ, tam POSIX, yerel Firefox, portun canlı ISO'su, fiziksel aygıtlar, disk kurulumu, AFS ve OTA henüz kapsamlı doğrulanmadı. Önerilen sıra [TASKS.md](TASKS.md) içinde.

## Deneylerin yeniden üretimi

- Temiz `git archive` kopyası kullan. [CI bağımlılıkları](../../.github/workflows/ci.yml) yanında UEFI testindeki `sfdisk` için Ubuntu'da `fdisk` gerekebilir.
- Varsayılan ölçüm `CC="ccache gcc" make -j4 efi && CC="ccache gcc" make -j4 pack`. Yalnız teşhis için başka kopyada `CC="ccache gcc" EXTRA_CFLAGS=-U_FORTIFY_SOURCE ARCTIAN_REQUIRE_UEFI=1 make -j4 pack`.
- QEMU betiklerini etkileşimsiz standart girdiyle (`</dev/null`) çalıştır; ilk denemelerin boş loglarını çekirdek hatası sayma. SMP ve izolasyon betikleri aynı `build/arctian.img` yoluna yazar ve `/tmp` altında sabit log adları kullanır; ayrı kopya kullan veya sırayla çalıştır. Aynı betiğin eşzamanlı iki koşusu için ayrı kopya yeterli değildir; sabit `/tmp` logu çakışır. UEFI testi yalnız loader işaretini zorunlu tutar; seri logdaki daha sonraki aşamaları ayrıca kontrol et.
- Bu ortamdaki `~/.capy/work/` logları ve test imajları scratch'tir; sonraki oturumda bulunacaklarını varsayma. Kalıcı sonuç kaydı [PROJECT_STATE.md](PROJECT_STATE.md).
