# Arctian OS | Oturum devri

**13 Aralık 2026 · bağımsız Arctian OS 1.4.1 · [kaynak tabanı](https://github.com/Mustafa-Kayra/Arctian-OS/commit/b9e412444db55042d59b34e466180c078f9bd8ac)**

Sistem Tanılama (#12) tabanda. #9 (`32fd522`) → #10 (`49bc088`) ve #11 (`cdb76e6`) ayrı geçmişlerden aynı altı belgeyi getirdi. #13 bu üç çalışmayı birleştirdi. GitHub’daki güncel durumu eski bir devir notundan çıkarma. Türkçe konuş, kod adlarını koru.

## İlk iki dakika

```sh
git status --short --branch
git rev-parse HEAD
git log -n 10 --oneline --decorate
git diff --stat
git diff --cached --stat
```

Önce [AGENTS.md](../../AGENTS.md), sonra [teknik durum](PROJECT_STATE.md), [görevler](TASKS.md), [kararlar](DECISIONS.md) ve [bağımlılık haritasını](ARCHITECTURE.md) oku. Son inceleme tabanı `b9e412444db55042d59b34e466180c078f9bd8ac`. Yeni HEAD varsa önce `git diff --stat b9e4124..HEAD` ile ilgili farkları bul. Taban nesnesi yoksa geçmişi doğrula; eski satır numaralarına güvenme.

## Teslim kapsamı

| Dosya | Neyi güncel tutar? |
|---|---|
| `AGENTS.md` | Geliştirme kuralları, oturum başlangıç ve bitiş adımları. |
| `docs/ai/ARCHITECTURE.md` | İki hedefin sınırları, modüller ve değişikliklerin etki alanı. |
| `docs/ai/PROJECT_STATE.md` | Teknik rapor, test ortamı, ölçümler, çelişkiler ve doğrulama sınırı. |
| `docs/ai/DECISIONS.md` | Talimat, gözlenen tasarım, gerekçe ve henüz verilmemiş karar ayrımı. |
| `docs/ai/TASKS.md` | İş sırası ve kabul ölçütleri. |
| `docs/ai/HANDOFF.md` | Bu oturumu bırakırken bilinmesi gerekenler ve ilk adım. |

Son çalışma yalnız [release.yml](../../.github/workflows/release.yml) ve `docs/ai/{PROJECT_STATE,DECISIONS,TASKS,HANDOFF}.md` kapsamındadır. Önizleme ZIP’i ve ISO’lar depoya eklenmedi. İşletim sistemi kaynakları, mevcut kurulum yolu ve `version.json` aynı kaldı.

**Yayın devri:** `make debug` için yeni bir çalışma kopyası kullan; bu hedef normal `build/arctian.iso` yolunu da yazar. Yeni yayın akışı bu nedenle iki kopya kullanır. İlk yetkili sürümde [R-01](TASKS.md) ile iki ISO’yu ve ortak özeti denetle. İş akışı ancak onu içeren commit’e yeni ve eşleşen sürüm etiketi gönderildiğinde otomatik yayın yapar. Mevcut sürümleri geriye dönük değiştirme. Yerel test için etiket gerekmiyor.

## Devralanın bilmesi gerekenler

1. **Hedef:** Kök `make pack` bağımsız çekirdektir. `9786e43..28b0cab` aralığındaki sekiz commit Debian/Linux ağırlıklıdır; ortak terminali de değiştirdi. Portta Süper+F ile Firefox ESR başlatılması bağımsız Firefox kanıtı değildir.
2. **Derleme:** Her derleyici için temiz ayrı bir ağaç kullan. Ubuntu 24.04’teki GCC 13 bağlantı hatası #10’un başlıklarıyla çözülmüş; derleyici güvenlik ayarlarını değiştirme. Entegrasyonda Debian GCC 13.3 normal ISO, BIOS ve UEFI ile disk seçiciye ulaştı. GCC 14.2’de terminalin bildirim hatası sürüyor.
3. **Yeniden deneme:** Ubuntu’da [CI bağımlılıklarına](../../.github/workflows/ci.yml) ek olarak `sfdisk` için `fdisk` gerekebilir. `make -j4 efi && make -j4 pack` sonrasında ISO kataloğunu ve seri günlüğü denetle. UEFI betiği erken bir yükleyici işaretiyle yetinir; `ebs=OK` ve `[mk] start` satırlarını ayrıca ara.
4. **Betikler:** QEMU kontrollerinde etkileşimsiz girdi (`</dev/null`), ağsız VM ve atılabilir imaj kullan. `test-isolation` ve `test-smp` aynı `build/arctian.img` yoluna yazar. Sabit `/tmp` kayıtları nedeniyle aynı betiğin farklı ağaçlardaki koşularını da sırayla çalıştır. SMP’de çevrimiçi AP ile görev devralmayı ayır; WLF başarı satırından sonra panik olup olmadığını denetle.
5. **Sınırlar:** İlk incelemede temiz ISO kökünde `.wlf` paketi yoktu. UEFI canlı medya ile yazılabilir imajda çok kullanıcılı test sonuçları farklıydı. Disk kurulumu, AFS kurtarma, OTA, imzalı dağıtım, kapsamlı POSIX, fiziksel donanım, gerçek ağ ve Firefox uçtan uca doğrulanmadı.

**Sıradaki öneri:** Onayla birlikte [P0-1](TASKS.md) için daha önce teslim edilen yerel GCC 14 ve `make test-boot` yamasını yeni Makefile ile karşılaştır. Bu yama #9–11’e dahil değildir. Yeniden yazmadan önce özgün yamayı ve `git diff` sonucunu kontrol et. İki derleyici ve iki firmware ile normal/debug kabulünü yeniden çalıştır; önceki sonuçları yeni ağaçta ölçülmüş sayma.
