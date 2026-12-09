# Architecture & Protocol Reference

Technical breakdown of the **Fingerprint Driver Hardware** desktop application, the native C `libfprint-2` Touch OEM (`tod-1`) Synaptics Validity driver, USB transport, cryptographic pairing, and on-chip biometric storage.

---

## System Architecture & Data Flow

Both the GTK4/Libadwaita app (`fingerprint-driver-hardware`) and Linux desktop or PAM clients talk strictly through upstream `fprintd` (`net.reactivated.Fprint`), backed by `libfprint-2-tod1-synaptics-hp.so`:

```mermaid
flowchart TD
    subgraph Desktop["Desktop, App & PAM Consumers"]
        APP["Fingerprint Driver Hardware App (GTK4 / Libadwaita)"]
        GNOME["GNOME Settings & GDM"]
        XFCE["XFCE / KDE / LightDM / Polkit"]
        CLI["fprintd-enroll / fprintd-verify / sudo"]
    end

    subgraph Daemon["System Biometric Service"]
        Fprintd["fprintd Service (net.reactivated.Fprint)"]
        PAM["libpam-fprintd (common-auth)"]
    end

    subgraph Driver["libfprint-2-tod1-synaptics-hp.so (Native C)"]
        TOD["TOD Plugin & GTask Async Engine (syna_hp_driver.c)"]
        USB["USB Bulk / Interrupt & Reset (syna_usb.c)"]
        TLS["TLS 1.2 0xC005 Channel (syna_tls.c)"]
        CAP["Timeslot Capture & Calibration (syna_capture.c)"]
        DB["StgWindsor Flash DB & Recovery (syna_flash.c)"]
        TUD["FS7600 Tudor Probe Scaffolding (syna_tudor.c)"]
    end

    subgraph Hardware["Synaptics USB Sensor & Local State"]
        Chip["USB Endpoints 0x01 / 0x81 / 0x82 / 0x83"]
        Flash["On-Chip Flash Partition 1, 6 & DB Partition"]
        Cache["/var/lib/synaptics-hp-tod/calib-*.bin"]
    end

    APP & GNOME & XFCE & CLI --> Fprintd
    PAM --> Fprintd
    Fprintd --> TOD
    TOD --> USB & TLS & CAP & DB & TUD
    USB --> Chip
    TLS & DB --> Flash
    CAP --> Cache
```

---

## Cryptographic Pairing & TLS Protocol

Validity sensors (`06CB:00B7`, `0x0d51` silicon) require mutual authentication over USB bulk endpoints `0x01` and `0x81` using custom-framed TLS 1.2 (`0x44 00 00 00`) with cipher suite `0xC005` (`TLS_ECDH_ECDSA_WITH_AES_256_CBC_SHA`):

```mermaid
sequenceDiagram
    participant Host as Host Driver (C / OpenSSL)
    participant Sensor as Synaptics 06CB:00B7 (0x0d51)

    Host->>Sensor: 0x01 (GetRomInfo), 0x19 (StartInfo), 0x43 02 (FwInfo)
    Host->>Sensor: 0x06 02 ... (init_hardcoded capability blob)
    Host->>Sensor: 0x3E + 0x40 (Read Flash Partition 1 TLVs)
    Sensor-->>Host: Encrypted PrivKey (id=4), HostCert (id=3), ServerECDH (id=6)
    Note over Host: Derive GWK from DMI product_name + product_serial<br/>Verify ServerECDH signature using hardcoded fwpub
    Host->>Sensor: 0x44 ClientHello (0xC005, compression=0x00, len(exts)-2 quirk)
    Sensor-->>Host: ServerHello + CertRequest (0x0140) + ServerHelloDone
    Host->>Sensor: Certificate (ac16 prefix) + ClientKEX (BE point) + CertVerify + CCS + Finished
    Sensor-->>Host: ChangeCipherSpec + Encrypted Finished
    Host->>Sensor: 0x75 Identify + Factory Bits + 0x39 LED + 0x02 Capture / Calibration
```

---

## Core Engineering Details

### 1. Capture, Retry & Enrollment State Machine (`syna_capture.c`, `syna_hp_driver.c`)
* **Idle poll timeout handling (`0x0007`)**: Firmware caps each `build_cmd_02` hardware poll window. When no finger touches before expiry, `get_prg_status2` returns `0x0007`. The driver stops capture (`0x04`), checks `GCancellable`, and re-arms without aborting D-Bus enrollment.
* **Per-touch transaction close (`0x69 00`) & bad-sample removal**: `syna_sensor_enroll_step()` keeps `key_inout` and `tmpl_inout` in local temporaries until both `0x6B` template updates pass, unconditionally closes each step with `0x69 00`, discards rejected samples cleanly, drains `EP_INT_IN`, and triggers a `450 ms` cancellable LED-off debounce (`FP_DEVICE_RETRY_CENTER_FINGER`) for GNOME and app retries.
* **Verify / Identify pre-capture**: `match_worker()` performs `glow_start`, then `syna_sensor_capture(SYNA_CAPTURE_IDENTIFY)`, then `glow_end` before running `0x5E` matching, handling both `05 ...` and `04 00 01 00 db` no-match packets.
* **Calibration caching**: Frame averaging and `bitpack` calibration blobs stay cached across reboots under `/var/lib/synaptics-hp-tod/` and are verified against Flash Partition `6` SHA-256.

### 2. Shared Flash Storage & `2.9.7` Guarded Recovery (`syna_flash.c`)
* **Inventory parsing**: Reads total database objects and root count as separate 16-bit fields (`u16` each).
* **Deleted-history recovery (`< 32 KiB` free)**: Before enrollment, the driver inspects the full live record tree. Only when zero active fingerprint templates and zero unrecognized records exist anywhere in the sensor database does the driver erase the template-database partition, recreate `StgWindsor`, and verify the rebuilt store before continuing enrollment.
* **Account protection**: If any active fingerprint from any account or any unknown record exists, automatic cleanup is skipped and details are logged to the `fprintd` journal.
* **Metadata retention**: Empty user metadata rows stay in place after template deletion to cut deleted-record churn across repeated enroll and remove cycles.

### 3. Desktop Application (`app/main.c`)
* Built with GTK4 and Libadwaita (`com.uzairshahid.FingerprintDriverHardware`).
* Prompts PolicyKit authorization before listing or changing prints for the signed-in account through `fprintd` D-Bus.
* Syncs a live fingerprint guide to `fprintd` `finger-present` and stage-progress signals without claiming access to raw images or sensor coordinates.
* Saves custom fingerprint aliases separately in private user config without altering system `fprintd` slots, and logs local timing and outcome counters without storing biometric templates or usernames.

### 4. USB Power & Systemd Isolation (`udev/`, `systemd/`)
* **`udev/60-synaptics-hp-tod.rules`**: Sets `ATTR{power/control}="on"`, `GROUP="plugdev"`, and `TAG+="uaccess"` so xHCI runtime autosuspend (`2000 ms`) does not drop active enrollment sessions on `06CB:00B7`.
* **`systemd/10-synaptics-hp-tod.conf`**: Adds `ReadWritePaths=-/var/lib/synaptics-hp-tod` to `fprintd.service` so calibration caching works cleanly under `ProtectSystem=strict`.

---

## Repository Structure

```text
.
├── .github/workflows/release.yml        # Tag-triggered GitHub Release publisher
├── LICENSE                              # GNU GPL v3 (+ LGPL-2.1 TOD driver sources)
├── PRODUCT.md                           # App & driver capability specification
├── README.md                            # Project overview & quick install
├── docs/
│   ├── ARCHITECTURE.md                  # System architecture, protocol & security
│   └── GUIDE.md                         # Build, releases archive, troubleshooting & uninstall
├── app/
│   ├── main.c                           # GTK4/Libadwaita app & D-Bus fprintd client
│   ├── meson.build                      # App Meson build & test configuration
│   ├── test_status.c                    # Unit tests for UI guidance & status text
│   ├── build-packages.sh                # Unified .deb and .rpm package builder
│   ├── com.uzairshahid.FingerprintDriverHardware.desktop
│   ├── com.uzairshahid.FingerprintDriverHardware.policy
│   ├── icons/hicolor/...                # Desktop application icons (16..512px)
│   └── packaging/rpm/fingerprint-driver-hardware.spec
├── src/
│   ├── syna_hp_driver.c                 # libfprint-2-tod1 entry & async GTask workers
│   ├── syna_usb.c / syna_usb.h          # GUsb bulk/interrupt transport & busy retries
│   ├── syna_tls.c / syna_tls.h          # TLS 1.2 0xC005, DMI GWK, CBC-HMAC engine
│   ├── syna_flash.c / syna_flash.h      # Flash partitions, StgWindsor & guarded recovery
│   ├── syna_capture.c / syna_capture.h  # Timeslot bytecode, calibration, capture & match
│   ├── syna_tudor.c / syna_tudor.h      # HP 840 G8 FS7600 Tudor probe scaffolding
│   └── syna_tables_data.c / syna_tables.h
├── tests/
│   └── test_protocol.c                  # Protocol, PRF, SID, table & TOD ABI unit tests
├── udev/60-synaptics-hp-tod.rules       # USB access & power/control="on" udev rules
├── systemd/10-synaptics-hp-tod.conf     # fprintd systemd ReadWritePaths override
├── debian/                              # Debian packaging metadata & maintainer scripts
├── scripts/
│   ├── build-packages.sh                # Wrapper invoking app/build-packages.sh
│   └── gen_tables.py                    # C protocol table generator script
└── releases/                            # Pre-built .deb, .rpm, SHA256SUMS & Windows .exe
```

---

## Security & Privacy

* **DMI Hardware Binding**: Partition 1 host private keys remain encrypted under AES-256-CBC + HMAC-SHA256 (`GWK`) derived from system DMI `product_name` and `product_serial`; plaintext private keys never touch disk.
* **Encrypted USB Channel**: Capture frames, template matching, and `StgWindsor` writes travel inside mutually authenticated TLS 1.2 (`0xC005`).
* **Local-Only Metrics**: The app stores local operation timing and retry outcomes without images, templates, finger labels, or usernames, and sends zero network telemetry.
