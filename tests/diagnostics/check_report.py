"""Dışa aktarılan tanılama .txt dosyalarını ekrandaki değerlerle karşılaştır.

Örnek (değerleri kendi test oturumunuzdan alın):
python3 tests/diagnostics/check_report.py tanilama-1.txt tanilama-2.txt \
    --build Standart --boot BIOS --cpus 4 --ram '1024 MiB' \
    --graphics 'GPU - Bochs/QEMU BGA (WC+AVX2)' --audio 'Ses (PC Speaker)'
"""
import argparse
import json
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("files", nargs="+", type=Path)
    parser.add_argument("--build", choices=("Standart", "Debug"), required=True)
    for field in ("boot", "cpus", "ram", "graphics", "audio"):
        parser.add_argument("--" + field, required=True)
    args = parser.parse_args()
    version_file = Path(__file__).resolve().parents[2] / "version.json"
    version = json.loads(version_file.read_text(encoding="utf-8"))["version"]
    expected = (
        "Arctian OS | Sistem Tanılama\n"
        f"Sürüm: {version}\nDerleme: {args.build}\nAçılış modu: {args.boot}\n"
        f"Etkin mantıksal CPU: {args.cpus}\nRAM (çekirdek): {args.ram}\n"
        f"Grafik sürücüsü: {args.graphics}\nSes sürücüsü: {args.audio}\n"
    ).encode("utf-8")
    # Tam bayt karşılaştırması: ilave alanları, kesik metni ve bozuk UTF-8'i reddet.
    for path in args.files:
        if path.read_bytes() != expected:
            parser.error(f"{path.name}: içerik beklenen tanılama raporuyla eşleşmedi")
        print(f"PASS: {path.name} ({len(expected)} bayt)")


if __name__ == "__main__":
    main()
