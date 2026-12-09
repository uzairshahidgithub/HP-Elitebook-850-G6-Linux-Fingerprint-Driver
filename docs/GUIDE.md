# Installation, Build, Releases & Troubleshooting Guide

Reference guide for building **Fingerprint Driver Hardware** from source, managing releases, verifying checksums, configuring desktop environments, and diagnosing hardware or service issues.

---

## Build from Source & Package Creation

### Build Dependencies (Ubuntu / Debian)
```bash
sudo apt-get install -y \
  meson ninja-build gcc pkg-config \
  libfprint-2-tod-dev libfprint-2-dev \
  libglib2.0-dev libgusb-dev libssl-dev libgtk-4-dev libadwaita-1-dev
```

### Compile & Run Unit Tests
```bash
# Build native TOD driver & run protocol tests
meson setup build-driver . --buildtype=release
ninja -C build-driver
meson test -C build-driver --verbose

# Build GTK4 / Libadwaita app & run status guidance tests
meson setup build-app app --buildtype=release
ninja -C build-app
meson test -C build-app --verbose
```

### Build Unified `.deb` & `.rpm` Packages
```bash
./scripts/build-packages.sh
```
This rebuilds `fingerprint-driver-hardware_<version>-1_amd64.deb` and `fingerprint-driver-hardware-<version>-1.x86_64.rpm` inside [`releases/`](../releases/) and refreshes [`releases/SHA256SUMS`](../releases/SHA256SUMS).

---

## Desktop & PAM Configuration

* **Guided App**: Launch `fingerprint-driver-hardware` from your application menu or terminal. It asks PolicyKit for authorization before reading or modifying prints for your signed-in account through `fprintd`.
* **GNOME**: **Settings -> System -> Users -> Fingerprint Login** shares the same `fprintd` biometric store.
* **XFCE / KDE / LightDM / CLI**:
  ```bash
  fprintd-enroll -f right-index-finger "$USER"
  fprintd-verify
  ```
* **Fedora / RHEL PAM activation**:
  ```bash
  sudo authselect enable-feature with-fingerprint || true
  ```

---

## Release History & Verification Status (`2.9.7`)

### Verification Matrix (`2.9.7`)

| Check | Result | Notes |
|---|---|---|
| Driver compile (`-Wall -Wextra -Werror`) | Passed | All driver targets compiled cleanly |
| Driver protocol tests | Passed (`4 / 4`) | Tables, TLS PRF/cert, SID/finger mapping, TOD ABI export |
| GTK4/Libadwaita app compile | Passed | App binary and status helper test target compiled |
| App status tests | Passed (`1 / 1`) | Error guidance and status string verification |
| `.deb` & `.rpm` packaging | Passed | Driver, app, udev rules, systemd drop-in & icons bundled |
| Release checksums | Passed | All entries in `releases/SHA256SUMS` verified |
| APT upgrade simulation (`2.9.6-1` -> `2.9.7-1`) | Passed | Package resolution verified |
| Sensor DB partition recovery (`2.9.7`) | Pending laptop install | Needs live run on hardware where 2.9.6 hit `12,544` bytes free (`22` DB objects, `0` live templates) |

### Release Archive (`releases/`)

Verify SHA-256 hashes before installing:
```bash
cd releases
sha256sum -c SHA256SUMS
```

| Version | Debian / Ubuntu `.deb` | Fedora / RPM `.rpm` | Key Changes |
|---|---|---|---|
| **2.9.7-1** | [`fingerprint-driver-hardware_2.9.7-1_amd64.deb`](../releases/fingerprint-driver-hardware_2.9.7-1_amd64.deb) | [`fingerprint-driver-hardware-2.9.7-1.x86_64.rpm`](../releases/fingerprint-driver-hardware-2.9.7-1.x86_64.rpm) | Guarded DB partition rebuild when 0 live templates and 0 unknown records remain |
| 2.9.4 to 2.9.6 | [2.9.6 `.deb`](../releases/fingerprint-driver-hardware_2.9.6-1_amd64.deb) | [2.9.6 `.rpm`](../releases/fingerprint-driver-hardware-2.9.6-1.x86_64.rpm) | Separate 16-bit DB object/root parsing, shared storage diagnostics |
| 2.9.0 to 2.9.3 | [2.9.3 `.deb`](../releases/fingerprint-driver-hardware_2.9.3-1_amd64.deb) | [2.9.3 `.rpm`](../releases/fingerprint-driver-hardware-2.9.3-1.x86_64.rpm) | Duplicate checks, ownership-checked delete, local aliases, notifications |
| 2.5.0 to 2.8.0 | [2.8.0 `.deb`](../releases/fingerprint-driver-hardware_2.8.0-1_amd64.deb) | [2.8.0 `.rpm`](../releases/fingerprint-driver-hardware-2.8.0-1.x86_64.rpm) | PolicyKit prompt, private local metrics, USB/open recovery improvements |
| 2.0.0 to 2.4.0 | [2.0.0 `.deb`](../releases/fingerprint-driver-hardware_2.0.0-1_amd64.deb) | [2.0.0 `.rpm`](../releases/fingerprint-driver-hardware-2.0.0-1.x86_64.rpm) | Combined GTK4 app + native TOD driver package, live stage guidance |
| Reference | N/A | [`sp154167-hp-windows11-reference.exe`](../releases/sp154167-hp-windows11-reference.exe) | Official HP SoftPaq `6.0.130.1110` (Windows reference; not runnable on Linux) |

Older `2.0.0` to `2.9.6` binaries remain available in [`releases/`](../releases/). Tagged releases with downloadable package assets are published at [GitHub Releases](https://github.com/uzairshahidgithub/HP-Elitebook-850-G6-Linux-Fingerprint-Driver/releases).

---

## Troubleshooting & Diagnostics

* **No device visible in `fprintd-list "$USER"`**:
  ```bash
  lsusb | grep -iE "06cb|138a"
  systemctl status fprintd.service --no-pager
  journalctl -u fprintd -b --no-pager
  ```
* **Verify `2.9.7` storage recovery logs after installing**:
  ```bash
  journalctl -b -u fprintd --no-pager | rg -i 'reclaiming deleted|history reclaimed|skipping automatic|storage inventory|database full'
  ```
* **Device stuck claimed or bus conflict with old `open-fprintd`**:
  ```bash
  sudo systemctl daemon-reload && sudo systemctl reset-failed fprintd && sudo systemctl restart fprintd
  ```
* **DMI pairing mismatch after motherboard replacement**:
  Flash Partition 1 host private key HMAC is bound to DMI `product_name` and `product_serial`. Re-pair once in Windows or clear Partition 1 provisioning before reopening on a replacement system board.

---

## Uninstall

* **Ubuntu / Debian**:
  ```bash
  sudo apt-get purge -y fingerprint-driver-hardware
  ```
* **Fedora / RHEL**:
  ```bash
  sudo dnf remove -y fingerprint-driver-hardware
  ```
