<div align="center">

<img src="app/icons/hicolor/256x256/apps/com.uzairshahid.FingerprintDriverHardware.png" width="112" alt="Fingerprint Driver Hardware Icon">

<h1>Fingerprint Driver Hardware for Linux</h1>

<p>Unified Linux driver and GTK4 desktop utility for Synaptics and Validity USB touch fingerprint readers (<code>06CB</code> / <code>138A</code>) across HP EliteBook, ZBook, ThinkPad, and compatible laptops using standard <code>fprintd</code>.</p>

<p>
  <a href="https://github.com/uzairshahidgithub/HP-Elitebook-850-G6-Linux-Fingerprint-Driver/releases/tag/v2.9.7"><img src="https://img.shields.io/badge/Release-v2.9.7-blue?style=flat-square" alt="Release v2.9.7"></a>
  <a href="https://github.com/uzairshahidgithub/HP-Elitebook-850-G6-Linux-Fingerprint-Driver/releases"><img src="https://img.shields.io/badge/Packages-.deb%20%7C%20.rpm-2ea44f?style=flat-square" alt="Ubuntu .deb and Fedora .rpm"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-GPL--3.0%20%2F%20LGPL--2.1-lightgrey?style=flat-square" alt="License"></a>
  <a href="https://github.com/uzairshahidgithub/HP-Elitebook-850-G6-Linux-Fingerprint-Driver/stargazers"><img src="https://img.shields.io/github/stars/uzairshahidgithub/HP-Elitebook-850-G6-Linux-Fingerprint-Driver?style=flat-square&label=Star%20Repo" alt="GitHub Stars"></a>
</p>

<p>If this driver gets your Linux fingerprint reader working, consider starring the repository so other laptop owners running the same sensor can find it.</p>

<p>
  <a href="https://github.com/uzairshahidgithub/HP-Elitebook-850-G6-Linux-Fingerprint-Driver/releases">Download v2.9.7</a> ·
  <a href="#supported-hardware">Supported Hardware</a> ·
  <a href="#quick-installation">Quick Install</a> ·
  <a href="docs/ARCHITECTURE.md">Architecture</a> ·
  <a href="docs/GUIDE.md">Build &amp; Troubleshooting</a>
</p>

</div>

---

<div align="left">

## Why This Exists

Many HP EliteBook, ZBook, ThinkPad, and Latitude laptops come with Synaptics Validity touch readers (`06CB:00B7`, `06CB:009A`, `138A:00AB`, `138A:0090`, `138A:0097`, `138A:009D`). These chips need a TLS 1.2 (`0xC005`) host handshake and flash calibration before Linux can scan a finger. Upstream `libfprint` leaves them unsupported, and older Python workarounds (`python3-validity` with `open-fprintd`) fight with GNOME, KDE, XFCE, and `systemd`.

**Fingerprint Driver Hardware** puts a native C `libfprint-2` Touch OEM (`tod-1`) driver, `udev` power rules, `fprintd` sandbox configuration, and a GTK4 Libadwaita enrollment app inside one package. Everything runs through the distribution's normal `fprintd` daemon and `pam_fprintd`, so login screens, lock screens, `sudo`, and desktop settings work together without custom forks.

## Supported Hardware

Any Linux laptop carrying one of these Synaptics or Validity USB IDs shares the same underlying Validity silicon (`SYN 57K0`, `VSI 55E`, `SYN 73A0`, `SYN 109A`):

| USB ID (`lsusb`) | Chip / Controller Family | Typical Laptops | Support Level |
|---|---|---|---|
| `06CB:00B7` | Synaptics Validity `0x0d51` / `0x0969` (`57K0`) | HP EliteBook 850 G6, 840 G6, ZBook G6 | Supported (tested on `06CB:00B7`) |
| `06CB:009A` | Synaptics Validity VFS7552 (`blobs_9a`) | Lenovo ThinkPad T470, T480, X1 Carbon | Supported (TLS 1.2 + capture) |
| `138A:00AB` | Validity `0x0d51` / `0x0969` | HP EliteBook 840 G5, ZBook G5 | Supported (TLS 1.2 + capture) |
| `138A:0090`, `0097`, `009D` | Validity VFS7500 / VFS7552 | ThinkPad T460/T470, Dell Latitude, HP G4/G5 | Supported (TLS 1.2 + capture) |
| `06CB:00C0`, `06CB:00D8` | Synaptics FS7600 Tudor (`sp154167.exe`) | HP EliteBook 840 G8 | Probe only (capture unsupported) |
| `06CB:00C4`, `00DF`, `00E9`, `00F0`, `0103`, `0104`, `0106` | Standard FS7600 Tudor | Newer Synaptics Tudor laptops | Fallback (defers to upstream `libfprint`) |

Check your reader before installing:

```bash
lsusb | grep -iE "06cb|138a"
```

## Quick Installation

Download **`v2.9.7-1`** from [GitHub Releases](https://github.com/uzairshahidgithub/HP-Elitebook-850-G6-Linux-Fingerprint-Driver/releases) or install straight from [`releases/`](releases/):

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

Installing replaces the older standalone `libfprint-2-tod1-synaptics-hp`, `open-fprintd`, and `python3-validity` packages cleanly via package metadata. Works with GNOME Settings, XFCE (`LightDM` + `pam_fprintd`), KDE Plasma, Cinnamon, Sway, Hyprland, and terminal CLI (`fprintd-enroll`, `fprintd-verify`).

## Documentation

* **[Architecture & Protocol (`docs/ARCHITECTURE.md`)](docs/ARCHITECTURE.md)**: System diagrams, TLS 1.2 `0xC005` pairing sequence, `0x0007` idle capture recovery, `2.9.7` flash partition rebuild logic, GTK4 app design, and repository layout.
* **[Build, Releases & Troubleshooting (`docs/GUIDE.md`)](docs/GUIDE.md)**: Meson build from source, full `2.0.0` to `2.9.7` package history and SHA-256 verification, desktop setup, diagnostics, and uninstall steps.
* **[Product Specification (`PRODUCT.md`)](PRODUCT.md)**: App scope, local privacy guarantees, and supported API boundaries.

## Limitations

* **HP EliteBook 840 G8 (`06CB:00C0`, `06CB:00D8`)**: Detected and probed only. The host-bound TLS pairing certificates needed for capture are not provisioned, so enrollment and verification do not run on those IDs.
* **Standard `fprintd` API limits**: The GTK4 app listens to `fprintd` contact, retry, and stage signals; it never accesses raw fingerprint images or touch coordinates.
* **GNOME Settings coexistence**: Upstream GNOME Settings has no per-panel switch to hide only fingerprint enrollment. Both the GTK4 app and GNOME Settings share the same `fprintd` store.
* **Latest `2.9.7` flash recovery**: Compiles cleanly, passes all unit checks (`4/4` driver protocol, `1/1` app status), and packages into `.deb`/`.rpm`, while the guarded empty-store partition rebuild in `2.9.7` still needs an on-device laptop run after installing.
* **Supported Linux targets**: Pre-built binaries target Ubuntu `26.04` (`amd64`) and compatible Fedora `x86_64` releases with GTK `4.12+` and Libadwaita `1.5+`. Other distributions can compile from source.

## License & Community

Licensed under **GNU GPL v3.0** ([`LICENSE`](LICENSE)), with the `libfprint-2-tod1` driver sources in `src/` dual-compatible under **LGPL-2.1-or-later**.

* **Author**: [Muhammad Uzair](https://github.com/uzairshahidgithub) ([uzairrshahid@gmail.com](mailto:uzairrshahid@gmail.com))
* **Hardware Reports & Issues**: [Open a GitHub Issue](https://github.com/uzairshahidgithub/HP-Elitebook-850-G6-Linux-Fingerprint-Driver/issues) with your laptop model and `lsusb` output.
* **Community**: [Codemo Teams Discord](https://linktr.ee/codemoteams)

</div>
