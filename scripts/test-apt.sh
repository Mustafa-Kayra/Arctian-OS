#!/usr/bin/env bash
# Gerçek APT entegrasyon testi (sürücü: scripts/apt_serial_test.py).
# Kullanım: scripts/test-apt.sh [iso] [zamanaşımı-sn]
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ISO="${1:-$ROOT/build/linux/arctian-linux-amd64.iso}"
TIMEOUT="${2:-1500}"
exec python3 -u "$ROOT/scripts/apt_serial_test.py" "$ISO" "$TIMEOUT" 2>&1 | tee "$ROOT/build/linux/test-apt/driver.log"
exit ${PIPESTATUS[0]}
