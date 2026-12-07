#!/usr/bin/env bash
set -euo pipefail

if [[ "${EUID}" -ne 0 ]]; then
  echo "Re-running with sudo..."
  exec sudo bash "$0" "$@"
fi

for d in \
  /usr/lib/x86_64-linux-gnu/libfprint-2/tod-1 \
  /usr/lib64/libfprint-2/tod-1 \
  /usr/lib/libfprint-2/tod-1
do
  rm -f "${d}/libfprint-2-tod1-synaptics-hp.so"
done

rm -f /usr/lib/udev/rules.d/60-synaptics-hp-tod.rules
rm -f /usr/lib/systemd/system/fprintd.service.d/10-synaptics-hp-tod.conf
rmdir /usr/lib/systemd/system/fprintd.service.d 2>/dev/null || true

if [[ "${1:-}" == "--purge" ]]; then
  rm -rf /var/lib/synaptics-hp-tod
fi

if command -v udevadm >/dev/null 2>&1; then
  udevadm control --reload-rules || true
fi
if [[ -d /run/systemd/system ]] && command -v systemctl >/dev/null 2>&1; then
  systemctl daemon-reload || true
  systemctl try-restart fprintd.service || true
fi

echo "Uninstalled libfprint-2-tod1-synaptics-hp."
