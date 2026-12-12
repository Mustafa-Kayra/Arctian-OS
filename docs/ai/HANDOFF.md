# Arctian OS | Oturum devri

**12 Aralık 2026 · bağımsız Arctian OS 1.4.1 · [temel commit](https://github.com/Mustafa-Kayra/Arctian-OS/commit/28b0cab144e3aae8982d9a3fd2a27c1ea9703118)**

İlk inceleme tamamlandı. **Bu aşamada işletim sistemi koduna dokunulmadı.** Kullanıcı yeni bir geliştirme görevi vermediyse listedeki işleri kendiliğinden uygulama. Türkçe konuş, kod adlarını koru.

## İlk iki dakika

```sh
git status --short --branch
git rev-parse HEAD
git log -n 8 --oneline --decorate
git diff --stat
git diff --cached --stat
```

Önce [AGENTS.md](../../AGENTS.md), sonra [teknik durum](PROJECT_STATE.md), [görevler](TASKS.md), [kararlar](DECISIONS.md) ve [bağımlılık haritasını](ARCHITECTURE.md) oku. Son inceleme tabanı `28b0cab144e3aae8982d9a3fd2a27c1ea9703118`. Yeni HEAD varsa önce `git diff --stat 28b0cab..HEAD` ile ilgili farkları bul. Taban nesnesi yoksa geçmişi doğrula; eski satır numaralarına güvenme.

## Teslim kapsamı

| Dosya | Neyi güncel tutar? |
|---|---|
| `AGENTS.md` | Geliştirme kuralları, oturum başlangıç ve bitiş adımları. |
| `docs/ai/ARCHITECTURE.md` | İki hedefin sınırları, modüller ve değişikliklerin etki alanı. |
| `docs/ai/PROJECT_STATE.md` | Teknik rapor, test ortamı, ölçümler, çelişkiler ve doğrulama sınırı. |
| `docs/ai/DECISIONS.md` | Talimat, gözlenen tasarım, gerekçe ve henüz verilmemiş karar ayrımı. |
| `docs/ai/TASKS.md` | İş sırası ve kabul ölçütleri. |
| `docs/ai/HANDOFF.md` | Bu oturumu bırakırken bilinmesi gerekenler ve ilk adım. |

İlk teslim yalnız bu altı dosyadır. Eski mimari ve migrasyon kılavuzları yerlerinde bırakıldı. Belgeler yerel çalışma kopyasında hazırlandı; ilk aşamada commit, GitHub push, PR, sürüm yayımlama veya disk kurulumu yapılmadı.

## Devralanın bilmesi gerekenler

1. **Hedef:** Kök `make pack` bağımsız çekirdektir. Son sekiz commit Debian/Linux portu ağırlıklıdır ve ortak kabuğu da değiştirdi. Süper+F ile `firefox-esr`, bağımsız hedefte `firefox.wlf` çalıştığını göstermez.
2. **Derleme:** GCC 13.3’te normal ISO disk seçiciye, debug ISO BIOS ve UEFI’de masaüstüne ulaştı. GCC 14.2’de iki bildirimsiz fonksiyon çağrısı derlemeyi durdurdu. Derleyici değiştirirken farklı çalışma ağacı kullan.
3. **Testler:** Stok `test-isolation` geçti; ayrı öz-testli debug BIOS koşularında sonradan panik görüldü. `test-smp` günlük koşulu uyuşmazlığında kaldı. UEFI canlı medya ve yazılabilir ham imajdaki çok kullanıcı sonuçları farklı. Kaynaklar, yeniden çalıştırma koşulları ve test edilemeyenler teknik raporda.
4. **Kapsam:** Temiz ISO’nun kök dizininde hiçbir `.wlf` paketi yoktu. Gömülü uygulamalar ayrı derlenir. İmzalı dağıtım, OTA, gerçek donanım ve Firefox uçtan uca doğrulanmadı.

**Sıradaki öneri:** Kod değişikliği için onay verilirse [P0-1](TASKS.md) ile başla. Her iki çağrı da `c39075b` ile ortak terminale girdi. Yeni bir bellek kopyalama uygulaması yazmadan, mevcut bildirimler ve `lib/crt.c` tanımları ile freestanding/hosted derlemelerin hangi başlıkları kullandığını karşılaştır. Uyarıyı kapatma. Yeni bulguları ve yalnız gerçekten çalıştırdığın testleri aynı görevde kaydet.
