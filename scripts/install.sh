#!/usr/bin/env bash
set -euo pipefail

# Universal Linux installer for libfprint-2-tod1-synaptics-hp
# Works with the portable .zip bundle or from a built source tree.

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"

if [[ "${EUID}" -ne 0 ]]; then
  echo "Re-running with sudo..."
  exec sudo bash "$0" "$@"
fi

find_so() {
  for candidate in \
    "${ROOT_DIR}/libfprint-2-tod1-synaptics-hp.so" \
    "${ROOT_DIR}/build/src/libfprint-2-tod1-synaptics-hp.so"
  do
    if [[ -f "${candidate}" ]]; then
      echo "${candidate}"
      return 0
    fi
  done
  return 1
}

SO_PATH="$(find_so || true)"
if [[ -z "${SO_PATH}" ]]; then
  echo "Error: libfprint-2-tod1-synaptics-hp.so not found."
  echo "Run 'meson setup build && ninja -C build' first, or run from the extracted .zip release."
  exit 1
fi

RULES_SRC="${ROOT_DIR}/udev/60-synaptics-hp-tod.rules"
[[ -f "${RULES_SRC}" ]] || RULES_SRC="${ROOT_DIR}/60-synaptics-hp-tod.rules"

SYSTEMD_SRC="${ROOT_DIR}/systemd/10-synaptics-hp-tod.conf"
[[ -f "${SYSTEMD_SRC}" ]] || SYSTEMD_SRC="${ROOT_DIR}/10-synaptics-hp-tod.conf"

# Detect distribution libfprint-2 TOD directory
TOD_DIR=""
if command -v pkg-config >/dev/null 2>&1 && pkg-config --exists libfprint-2-tod-1 2>/dev/null; then
  TOD_DIR="$(pkg-config --variable=tod_driversdir libfprint-2-tod-1 2>/dev/null || true)"
fi
if [[ -z "${TOD_DIR}" ]]; then
  for d in \
    /usr/lib/x86_64-linux-gnu/libfprint-2/tod-1 \
    /usr/lib64/libfprint-2/tod-1 \
    /usr/lib/libfprint-2/tod-1
  do
    if [[ -d "$(dirname "$d")" ]]; then
      TOD_DIR="$d"
      break
    fi
  done
fi
TOD_DIR="${TOD_DIR:-/usr/lib/x86_64-linux-gnu/libfprint-2/tod-1}"

echo "[1/5] Removing conflicting legacy drivers if present..."
if command -v systemctl >/dev/null 2>&1; then
  systemctl stop open-fprintd.service python3-validity.service 2>/dev/null || true
fi
if command -v dpkg >/dev/null 2>&1; then
  if dpkg -s python3-validity >/dev/null 2>&1 || dpkg -s open-fprintd >/dev/null 2>&1; then
    DEBIAN_FRONTEND=noninteractive apt-get purge -y open-fprintd python3-validity || true
    DEBIAN_FRONTEND=noninteractive apt-get install --reinstall -y fprintd libpam-fprintd || true
  fi
fi

echo "[2/5] Installing TOD module to ${TOD_DIR}..."
install -d -m 0755 "${TOD_DIR}"
install -m 0755 "${SO_PATH}" "${TOD_DIR}/libfprint-2-tod1-synaptics-hp.so"

echo "[3/5] Installing udev rule and systemd drop-in..."
install -d -m 0755 /usr/lib/udev/rules.d
install -m 0644 "${RULES_SRC}" /usr/lib/udev/rules.d/60-synaptics-hp-tod.rules

install -d -m 0755 /usr/lib/systemd/system/fprintd.service.d
install -m 0644 "${SYSTEMD_SRC}" /usr/lib/systemd/system/fprintd.service.d/10-synaptics-hp-tod.conf

echo "[4/5] Preparing calibration cache directory (/var/lib/synaptics-hp-tod)..."
install -d -m 0700 -o root -g root /var/lib/synaptics-hp-tod

echo "[5/5] Reloading udev, systemd, and fprintd..."
if command -v udevadm >/dev/null 2>&1; then
  udevadm control --reload-rules || true
  udevadm trigger --subsystem-match=usb || true
fi
if [[ -d /run/systemd/system ]] && command -v systemctl >/dev/null 2>&1; then
  systemctl daemon-reload || true
  systemctl reset-failed fprintd.service 2>/dev/null || true
  systemctl restart fprintd.service || true
fi

echo "Done! Verify with: fprintd-list \"\$USER\""
