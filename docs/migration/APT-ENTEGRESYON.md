# APT ve dpkg Entegrasyonu (Debian tabanı ↔ Arctian paket ekosistemi)

Durum: **A2/A5** — terminal üzerinden tam APT/dpkg desteği etkin, Arctian paket
yöneticisi (DuckStore/.wlf) aynen korunuyor.

## 1. Mevcut paket yöneticisi mimarisi (analiz)

| Bileşen | Konum | Ne yönetir | Veri deposu |
|---|---|---|---|
| DuckStore (Store GUI) | `desktop/apps/duckstore`, `desktop/store.c` | `.wlf` uygulamaları | `C:/apps/*.wlf` (AFS / host FS) |
| `.wlf` kayıt | `desktop/dynapps.c` (`dyn_register`, `dyn_scan_afs`) | dinamik uygulamalar | `C:/apps` + bellek içi sicil |
| İmza doğrulama | `desktop/wlf.c` (`wlf_validate`), RSA-2048+SHA-256 | paket bütünlüğü | — |
| Store sunucusu | `store/server/duckstore_server.py`, `store/web/` | mağaza kataloğu | `data/appmeta.json` |
| **APT/dpkg** | Debian tabanı | sistem paketleri | `/var/lib/dpkg`, `/etc/apt` |

`store_install()` yalnızca `C:/apps` altına imzalı `.wlf` yazar (`store.c`); hiçbir
durumda sistem dizinlerine (`/usr`, `/etc/apt`, `/var/lib/dpkg`) dokunmaz. **Veri
depoları zaten ayrık** — çakışma için ortak zemin yoktur.

## 2. Terminal entegrasyonu (gerçek komutlar)

`asi_posix_t`'ye `spawn_capture` eklendi (yapısal ABI'nin sonuna; kernel tarafında
NULL kalır, Linux host'ta gerçeklenir). Terminalin bilinmeyen komut dalı artık
komutu `/bin/sh -c` ile gerçek süreç olarak çalıştırır ve çıktıyı terminale akıtır:

- `sudo apt update` / `sudo apt upgrade` / `sudo apt install PAKET` /
  `sudo apt remove PAKET` / `sudo apt search PAKET` / `sudo apt autoremove`
- `dpkg -i PAKET.deb`, `dpkg -l`, `dpkg -s PAKET`
- `.deb` kurulumu: `dpkg -i` ile (bağımlılıklar `apt -f install` ile çözülür)
- Boru/yönlendirme: `apt search curl | grep client` terminalin kendi
  boru düzeni üzerinden çalışır

Borulama notu: terminal, komut çıktısını kendi tamponuna alır; `apt`'nin ilerleme
çizgileri tty olmadığından doğrusal akar. Etkileşimli tam kabuk (`bash`) oturumu
için A3'teki Wayland terminal köprüsü gerekir.

## 3. Birlikte çalışma kuralları (veri tabanı ayrımı)

1. **APT yalnızca sistem paketlerini yönetir.** `/usr`, `/etc`, `/var/lib/dpkg`
   altına yalnızca apt/dpkg yazar.
2. **DuckStore yalnızca `C:/apps` altındaki `.wlf` paketlerini yönetir.**
   `store_install()` bu alanın dışına yazmaz (kod düzeyinde garantili).
3. **Hiçbir araç diğerinin kaydını değiştirmez:** Store GUI apt veritabanını
   okumaz/yazmaz; apt, AFS'teki `.wlf` dosyalarını görmez.
4. **Çakışma önleme:** Bir .deb bir `C:/apps` yoluna yazamaz (dosya sistemi
   köprüsü `~/.arctian-host` ile sınırlıdır); bir `.wlf` kurulumu dpkg veri
   tabanına dokunamaz.
5. Store GUI'nin gelecek "Sistem (APT)" bölümü (A5) apt'yi yalnızca
   `spawn_capture` üzerinden salt-okunur sorgular (`apt list --installed`,
   `apt search`) ve kurulum/kaldırma isteğini `sudo apt` ile açıkça çalıştırır.

## 4. Kanıt

- **Host**: Arctian Terminal'de `apt --version` → `apt 2.8.4 (amd64)`
  (headless ekran görüntüsü, `linux/desktop-host/README.md`).
- **Canlı ISO**: `scripts/test-apt.sh` — QEMU serial oturumunda
  `sudo apt-get update` + `sudo apt-get install -y htop` + `htop --version`
  gerçek ağ üzerinden; çıktı `build/linux/test-apt/serial.log`.
