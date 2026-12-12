# Görev kaydı

## Tamamlandı — 12 Aralık 2026

- [x] `28b0cab` kaynak ağacını, sürüm belgelerini, geçmişi ve son sekiz commitin etkisini incele.
- [x] Bağımsız çekirdek ile Debian portunun bağımlılık ve test sınırlarını [haritalandır](ARCHITECTURE.md).
- [x] Temiz kaynak kopyalarıyla derleme ve QEMU kontrollerini yap; başarısızlıklarla birlikte [kaydet](PROJECT_STATE.md). Çalışma kurallarını ve [kararları](DECISIONS.md) kalıcılaştır.
- [x] Temiz yerel derlemede bellek/dize ve biçimlendirme başlıklarını host glibc'den ayır. Ubuntu 24.04 üzerinde özel bayrak olmadan `make -j4 efi && make -j4 pack`, BIOS/UEFI katalog girdileri ve Slot B alanı doğrulandı. Bkz. [teknik durum](PROJECT_STATE.md).

## Devam eden

Yeni uygulama işi açık değil.

## Bekleyen — önerilen sıra

Öncelikler öneridir; kod değişikliği onayı değildir.

1. **Test ve yayın girdilerini uzlaştır.** SMP kabulünün aradığı işareti ve WLF testi sonrası `panic: Debug` olayını ayrı ele al; panik varken başarılı tam açılış raporlama. Kırık README bağlantısını, bulunmayan ağ testi ile Office/OTA betiklerini ve SDK çağrı biçimini ayrı düzelt. Yayın öncesi WLF/OTA güven köklerinin test anahtarından ayrı olduğunu teyit et. Kabul: temiz checkout'ta bağlantı ve test hedefleri gerçek kontroller yapar; yayın girdileri sırları depoya almadan doğrulanır. Anahtar değişimi veya yayınlama ayrı karardır.
2. **Kurulum ve veri sürekliliğini doğrula.** Yalnız atılabilir disk imajlarıyla BIOS/UEFI kurulum, yeniden açılış, mevcut GPT/ESP koruması, AFS yazma/flush/yeniden bağlama, kesintili commit ve A/B geri dönüş senaryolarını kontrol et. İçerik ve bölüm tablosunu önce/sonra karşılaştır.
3. **Sistem Sağlığı ekranı.** Mevcut ASI ve `klog` üzerinden doğrulanabilen sürüm, firmware modu, RAM, CPU, disk ve son açılış verilerini göster. Tanılama raporunu dışarı aktar; okunamayan veya desteklenmeyen alanları açıklığa kavuştur. Disk onarımı yapma.
4. **Ring-3 uygulama kabulünü genişlet.** POSIX test ELF'lerini konukta çalıştır, sinyal/VM sonuçlarını ve `uname`, `rseq`, robust list sözleşmelerini kaydet. Klasik WLF, ELF WLF, imza/izin retleri ve Wayland istemcisini ayrı doğrula. Paket kataloğunun yayın kaynağını ve tarayıcı sandbox sınırlarını incele.
5. **Aygıt ve port kapsamını ayrı tut.** Donanım bazında giriş, ağ, ses, USB ve grafik aktarımı için ölçüm yap. Debian portu görevi verilirse kendi `scripts/test-*.py` ve `linux-test-*` hedeflerini kullan; yol haritası durumlarını gerçekleşen kanıta göre güncelle.

Son oturumun kapsamı ve yeniden başlama noktası: [HANDOFF.md](HANDOFF.md).
