# Bağımsız Arctian OS açılış testi

Kök dizinde `make -j4 test-boot` çalıştır. Derleyici seçmek için örneğin
`make -j4 CC=gcc-14 test-boot` kullan. Derleyici değiştirdiğinde temiz ayrı
bir çalışma kopyası kullan; nesne anahtarı derleyici sürümünü içermez.
Ubuntu 24.04 bağımlılıkları [PR iş akışında](../../.github/workflows/boot.yml).

- Her iki ISO için de UEFI zorunlu. `pack DEBUG=0` ve `pack DEBUG=1`
  ayrı ayrı `build/test-boot/{normal,debug}/arctian.iso` üretir.
  `make debug` aynı debug paketine ek bir ad verir; testi çalıştırmak
  normal `build/arctian.iso` veya `build/arctian.img` dosyasını değiştirmez.
- Test her ISO'yu SeaBIOS (`pc`) ve OVMF (`q35`) ile QEMU TCG altında
  açar. Konuğa yalnızca salt okunur CD bağlanır; ağ ve hedef disk yoktur.
  Gerekirse `QEMU`, `QEMU_ROM_DIR` ve eşleşen `OVMF_CODE` / `OVMF_VARS`
  yollarını ortamda belirt. VARS şablonu her deneme için geçici kopyalanır.
- 60 saniye içinde firmware devri, çekirdek başlangıcı ve doğru hedef
  sırasıyla görülmeli. Normalde etkin framebuffer, sıfır disk ve çizilmiş
  kurulum seçicisi; debug'da masaüstüne devir ve gerçek ilk ekran sunumu
  aranır. Normalde kurulum diski bulunmadığı uyarısı beklenir.
- Ardından beş saniye daha gözlemlenir. Kritik seri kayıt, erken kapanma,
  çalışmayan VM, tek renkli veya alınamayan görüntü başarısızlıktır.
  Seri günlükler ve QMP görüntüleri `build/test-boot/*.log` ve `*.png`
  altındadır. Hazır ISO'ları yeniden açmak için
  `python3 tests/boot/run.py --out build/test-boot` kullan.

Bu test işletim sistemini kurmaz. Ekran içeriğinin görsel kalitesini,
kullanıcı etkileşimini, uzun süreli kararlılığı veya fiziksel donanımı
kanıtlamaz. Çevrimdışı kabul testleri tek başına QEMU çalışması değildir.
