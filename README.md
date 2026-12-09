<div align="center">

<img src="app/icons/hicolor/256x256/apps/com.uzairshahid.FingerprintDriverHardware.png" width="112" alt="Fingerprint Driver Hardware Icon">

<h1>Fingerprint Driver Hardware</h1>

<p>A unified Linux fingerprint package combining a <strong>GTK4 / Libadwaita guided health &amp; enrollment app</strong> with a <strong>native C <code>libfprint-2</code> TOD driver</strong> for HP EliteBook Synaptics Validity sensors — working natively with <code>fprintd</code>, GNOME, XFCE, KDE, and PAM.</p>

<p>
  <a href="https://github.com/uzairshahidgithub/HP-Elitebook-850-G6-Linux-Fingerprint-Driver/releases"><img src="https://img.shields.io/badge/Release-v2.9.7-blue?style=flat-square" alt="Release v2.9.7"></a>
  <a href="https://github.com/uzairshahidgithub/HP-Elitebook-850-G6-Linux-Fingerprint-Driver/releases"><img src="https://img.shields.io/badge/Platform-Ubuntu%20%7C%20Fedora-informational?style=flat-square" alt="Ubuntu and Fedora"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-GPL--3.0%20%2F%20LGPL--2.1-green?style=flat-square" alt="License"></a>
</p>

<p>
  <a href="https://github.com/uzairshahidgithub/HP-Elitebook-850-G6-Linux-Fingerprint-Driver/releases">Download Releases</a> ·
  <a href="#quick-installation">Quick Install</a> ·
  <a href="docs/ARCHITECTURE.md">Architecture</a> ·
  <a href="docs/GUIDE.md">Build &amp; Troubleshooting</a>
</p>

</div>

---

<div align="left">

## Overview

Many HP business laptops ship with Synaptics Validity Touch fingerprint sensors with no official HP Linux driver. **Fingerprint Driver Hardware** replaces legacy Python workarounds (`python3-validity` / `open-fprintd`) with a single native package:

- **Combined App + Native TOD Driver**: Ships the GTK4/Libadwaita `fingerprint-driver-hardware` app, `libfprint-2-tod1-synaptics-hp.so`, USB `udev` rules (`power/control="on"`), PolicyKit policy, and `fprintd` systemd override together.
- **Standard `fprintd` Integration**: Enrolls directly into the system biometric store so **GNOME Settings**, **XFCE**, **KDE**, `sudo`, and display managers work out of the box.
- **On-Chip Storage & Guarded Recovery (`2.9.7`)**: Uses hardware `StgWindsor` flash templates, persists calibration across reboots, and safely reclaims stale deleted-record history when zero live templates remain.

## Supported Hardware

| USB ID | Target Laptop / Sensor Family | Status |
|---|---|---|
| `06CB:00B7` | **HP EliteBook 850 G6 / 840 G6 / ZBook G6** (`0x0d51`) | Supported (TLS 1.2 + capture; tested on `06CB:00B7`) |
| `06CB:009A` | Synaptics / ThinkPad Validity | Supported (TLS 1.2 + capture) |
| `138A:00AB` | HP EliteBook 840 G5 / ZBook G5 | Supported (TLS 1.2 + capture) |
| `138A:0090`, `0097`, `009D` | Synaptics VFS7500 / 7552 Series | Supported (TLS 1.2 + capture) |
| `06CB:00C0`, `06CB:00D8` | HP EliteBook 840 G8 (`sp154167.exe` Tudor) | Probe only (capture not yet supported) |
| `06CB:00C4`, `00DF`, `00E9`, `00F0`, `0103`, `0104`, `0106` | Standard FS7600 Tudor Series | Fallback (`defers to upstream libfprint`) |

## Quick Installation

Download **`v2.9.7-1`** from [GitHub Releases](https://github.com/uzairshahidgithub/HP-Elitebook-850-G6-Linux-Fingerprint-Driver/releases) (or use the [`releases/`](releases/) folder directly):

**Ubuntu / Debian (`amd64`):**
```bash
sudo apt install ./releases/fingerprint-driver-hardware_2.9.7-1_amd64.deb
fprintd-list "$USER"
fingerprint-driver-hardware
```

**Fedora / RHEL / openSUSE (`x86_64`):**
```bash
sudo dnf install ./releases/fingerprint-driver-hardware-2.9.7-1.x86_64.rpm
sudo authselect enable-feature with-fingerprint || true
fprintd-list "$USER"
fingerprint-driver-hardware
```

Upgrading automatically replaces the older standalone `libfprint-2-tod1-synaptics-hp`, `open-fprintd`, and `python3-validity` packages.

## Documentation

- **[Architecture & Protocol (`docs/ARCHITECTURE.md`)](docs/ARCHITECTURE.md)** — Mermaid architecture diagrams, TLS 1.2 `0xC005` pairing sequence, flash `StgWindsor` DB, and repository layout.
- **[Build, Releases & Troubleshooting (`docs/GUIDE.md`)](docs/GUIDE.md)** — Meson build steps, full `2.0.0–2.9.7` package history & SHA-256 checksums, verification table, diagnostics, and uninstall steps.
- **[Product Specification (`PRODUCT.md`)](PRODUCT.md)** — App behavior, local metrics policy, and hardware/OS boundaries.

## Limitations

- **HP EliteBook 840 G8 (`06CB:00C0` / `00D8` Tudor)**: Probed for identification only; host TLS pairing certificates required for capture are not provisioned, so fingerprint enrollment/verification is not supported on those IDs.
- **Standard `libfprint` / `fprintd` Boundaries**: The app relies strictly on `fprintd` D-Bus signals (`finger-present`, retries, stages) and does not access raw fingerprint images or touch coordinates.
- **GNOME Settings Visibility**: Upstream GNOME Settings exposes no per-panel switch to hide only fingerprint enrollment while keeping `fprintd` active; both clients share the same system store.
- **Hardware Status**: `2.9.7` compiles, passes all unit checks (`4/4` driver protocol, `1/1` app status), and builds `.deb`/`.rpm` cleanly; interactive touch enrollment and `2.9.7` flash partition recovery still require on-device laptop verification.
- **Supported Targets**: Pre-built `.deb`/`.rpm` binaries target Ubuntu `26.04` (`amd64`) and compatible Fedora `x86_64` releases with GTK `4.12+` and Libadwaita `1.5+`.

## License & Support

- **License**: GNU General Public License v3.0 ([`LICENSE`](LICENSE)); `libfprint-2-tod1` driver sources in `src/` are dual-compatible with `LGPL-2.1-or-later`.
- **Author**: [Muhammad Uzair](https://github.com/uzairshahidgithub) · [uzairrshahid@gmail.com](mailto:uzairrshahid@gmail.com)
- **Community & Issues**: [GitHub Issues](https://github.com/uzairshahidgithub/HP-Elitebook-850-G6-Linux-Fingerprint-Driver/issues) · [Codemo Teams](https://linktr.ee/codemoteams)

</div>
