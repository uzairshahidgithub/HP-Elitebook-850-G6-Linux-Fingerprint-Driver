%{!?_udevrulesdir:%global _udevrulesdir /usr/lib/udev/rules.d}
%{!?_unitdir:%global _unitdir /usr/lib/systemd/system}
%if "%{_sharedstatedir}" == "/usr/com"
%global _sharedstatedir /var/lib
%endif

Name:           fingerprint-driver-hardware
Version:        2.9.7
Release:        1%{?dist}
Summary:        Combined fingerprint health application and Synaptics TOD driver
License:        GPL-3.0-or-later AND LGPL-2.1-or-later
Source0:        %{name}-%{version}.tar.gz

BuildRequires:  gcc
BuildRequires:  meson >= 0.60
BuildRequires:  ninja-build
BuildRequires:  pkgconfig(gio-unix-2.0) >= 2.68
BuildRequires:  pkgconfig(glib-2.0) >= 2.68
BuildRequires:  pkgconfig(gusb) >= 0.3.0
BuildRequires:  pkgconfig(libcrypto)
BuildRequires:  pkgconfig(libfprint-2-tod-1) >= 1.90
BuildRequires:  pkgconfig(libfprint-2) >= 1.90
BuildRequires:  pkgconfig(gtk4) >= 4.12
BuildRequires:  pkgconfig(libadwaita-1) >= 1.5

Requires:       fprintd >= 1.90
Requires:       libfprint-2-tod1 >= 1.90
Requires:       gtk4 >= 4.12
Requires:       libadwaita >= 1.5
Requires:       libgusb >= 0.3.0
Requires:       polkit
Provides:       libfprint-2-tod1-synaptics-hp = 1.0.0
Obsoletes:      libfprint-2-tod1-synaptics-hp < 2.0.0
Conflicts:      libfprint-2-tod1-synaptics-hp
Conflicts:      open-fprintd
Conflicts:      python3-validity

%description
A single package containing the Fingerprint Driver Hardware GTK4 application,
the native libfprint TOD module for supported Synaptics Validity sensors, udev
rules, and the fprintd systemd configuration. HP EliteBook 840 G8 Tudor devices
are probed but do not support capture in this driver version.

%prep
%setup -q -n fingerprint-driver-hardware-%{version}

%build
meson setup build-driver . \
  --prefix=%{_prefix} \
  --libdir=%{_libdir} \
  --buildtype=release \
  -Dtod_driver_dir=%{_libdir}/libfprint-2/tod-1 \
  -Dudev_rules_dir=%{_udevrulesdir} \
  -Dsystemd_unit_dir=%{_unitdir}
meson compile -C build-driver
meson setup build-app app --prefix=%{_prefix} --libdir=%{_libdir} --buildtype=release
meson compile -C build-app

%check
meson test -C build-driver --print-errorlogs
meson test -C build-app --print-errorlogs

%install
DESTDIR=%{buildroot} meson install -C build-driver --no-rebuild
DESTDIR=%{buildroot} meson install -C build-app --no-rebuild
install -d -m 0700 %{buildroot}%{_sharedstatedir}/synaptics-hp-tod
install -D -m 0644 README.md %{buildroot}%{_datadir}/doc/%{name}/README.md
install -D -m 0644 debian/copyright %{buildroot}%{_datadir}/licenses/%{name}/copyright
strip --strip-unneeded %{buildroot}%{_libdir}/libfprint-2/tod-1/libfprint-2-tod1-synaptics-hp.so

%post
/sbin/ldconfig
if [ -x /usr/bin/udevadm ]; then
    /usr/bin/udevadm control --reload-rules >/dev/null 2>&1 || :
    /usr/bin/udevadm trigger --subsystem-match=usb >/dev/null 2>&1 || :
fi
if [ -d /run/systemd/system ]; then
    /usr/bin/systemctl daemon-reload >/dev/null 2>&1 || :
    /usr/bin/systemctl try-restart fprintd.service >/dev/null 2>&1 || :
fi

%postun
/sbin/ldconfig
if [ -d /run/systemd/system ]; then
    /usr/bin/systemctl daemon-reload >/dev/null 2>&1 || :
    /usr/bin/systemctl try-restart fprintd.service >/dev/null 2>&1 || :
fi

%files
%license %{_datadir}/licenses/%{name}/copyright
%doc %{_datadir}/doc/%{name}/README.md
%{_bindir}/fingerprint-driver-hardware
%{_datadir}/applications/com.uzairshahid.FingerprintDriverHardware.desktop
%{_datadir}/polkit-1/actions/com.uzairshahid.FingerprintDriverHardware.policy
%{_datadir}/icons/hicolor/16x16/apps/com.uzairshahid.FingerprintDriverHardware.png
%{_datadir}/icons/hicolor/24x24/apps/com.uzairshahid.FingerprintDriverHardware.png
%{_datadir}/icons/hicolor/32x32/apps/com.uzairshahid.FingerprintDriverHardware.png
%{_datadir}/icons/hicolor/48x48/apps/com.uzairshahid.FingerprintDriverHardware.png
%{_datadir}/icons/hicolor/64x64/apps/com.uzairshahid.FingerprintDriverHardware.png
%{_datadir}/icons/hicolor/128x128/apps/com.uzairshahid.FingerprintDriverHardware.png
%{_datadir}/icons/hicolor/256x256/apps/com.uzairshahid.FingerprintDriverHardware.png
%{_datadir}/icons/hicolor/512x512/apps/com.uzairshahid.FingerprintDriverHardware.png
%{_libdir}/libfprint-2/tod-1/libfprint-2-tod1-synaptics-hp.so
%{_udevrulesdir}/60-synaptics-hp-tod.rules
%{_unitdir}/fprintd.service.d/10-synaptics-hp-tod.conf
%dir %attr(0700,root,root) %{_sharedstatedir}/synaptics-hp-tod

%changelog
* Thu Dec 10 2026 Muhammad Uzair <uzairrshahid@gmail.com> - 2.9.7-1
- Reclaim deleted history only after checking the live fingerprint database tree.
- Erase only the dedicated template partition when it contains no active or unknown records.
- Verify StgWindsor storage before continuing enrollment.

* Thu Dec 10 2026 Muhammad Uzair <uzairrshahid@gmail.com> - 2.9.6-1
- Parse Synaptics DB object and root counts at their actual 16-bit widths.
- Report deleted-record history and precise shared flash capacity on exhaustion.
- Explain that deleting prints does not safely compact sensor storage.

* Thu Dec 10 2026 Muhammad Uzair <uzairrshahid@gmail.com> - 2.9.5-1
- Remove only empty current-user fingerprint metadata before enrollment
- Emit shared sensor storage counts in fprintd warnings for diagnosis

* Thu Dec 10 2026 Muhammad Uzair <uzairrshahid@gmail.com> - 2.9.4-1
- Explain shared storage exhaustion when the current account has no prints
- Log privacy-preserving global storage counts during enrollment checks

* Thu Dec 10 2026 Muhammad Uzair <uzairrshahid@gmail.com> - 2.9.3-1
- Report final enrollment progress only after the fingerprint is committed to flash
- Check reader capacity during enrollment and before creating account records
- Roll back empty account records when a fingerprint save fails

* Thu Dec 10 2026 Muhammad Uzair <uzairrshahid@gmail.com> - 2.9.2-1
- Prevent used-slot enrollment and match physical duplicates before enrollment
- Verify sensor record ownership and deletion before reporting a successful removal
- Report shared reader storage exhaustion with actionable detail

* Thu Dec 10 2026 Muhammad Uzair <uzairrshahid@gmail.com> - 2.9.1-1
- Set the app window icon explicitly so the desktop theme icon appears in the window switcher

* Wed Dec 09 2026 Muhammad Uzair <uzairrshahid@gmail.com> - 2.9.0-1
- Add local custom fingerprint display names and clear them when prints are removed
- Show success popups and desktop notifications after enrollment and Test matches
- Guide small finger repositioning at each accepted enrollment stage
- Install the supplied artwork as a rounded hicolor application icon

* Wed Dec 09 2026 Muhammad Uzair <uzairrshahid@gmail.com> - 2.8.0-1
- Authenticate through the desktop PolicyKit agent before showing account fingerprints
- Show saved fingerprints even when the sensor is busy or cannot be opened
- Record local verification match outcomes without biometric samples or account names

* Wed Dec 09 2026 Muhammad Uzair <uzairrshahid@gmail.com> - 2.7.0-1
  Borrow libfprint-owned USB handles and log sensor protocol failures.

* Wed Dec 09 2026 Muhammad Uzair <uzairrshahid@gmail.com> - 2.6.0-1
  Reuse an active USB handle across in-session sensor resets.

* Wed Dec 09 2026 Muhammad Uzair <uzairrshahid@gmail.com> - 2.5.0-1
  Recover stale USB handles after failed reader opens and improve busy error guidance.

* Wed Dec 09 2026 Muhammad Uzair <uzairrshahid@gmail.com> - 2.4.0-1
- Report live finger state from the TOD module to fprintd and the app
- Retry 0xd51 no-scan results and validate the capture metadata length
- Log sensor quality outcomes without saving biometric data

* Wed Dec 09 2026 Muhammad Uzair <uzairrshahid@gmail.com> - 2.3.0-1
- Show live sensor contact from fprintd finger-present property changes
- Preserve green accepted-stage feedback after finger lift

* Wed Dec 09 2026 Muhammad Uzair <uzairrshahid@gmail.com> - 2.2.0-1
- Add actionable handling for common fprintd and system D-Bus errors
- Reconnect through a fresh system bus connection for each operation
- Report reader-release failures and verify fingerprint removal results

* Wed Dec 09 2026 Muhammad Uzair <uzairrshahid@gmail.com> - 2.1.0-1
- Add accepted-stage enrollment diagram and local operation quality metrics
- Confirm each new enrollment appears in the current account's fprintd list
- Replace the previous standalone driver RPM

* Wed Dec 09 2026 Muhammad Uzair <uzairrshahid@gmail.com> - 2.0.0-1
- Bundle GTK4 app and native Synaptics TOD driver in one package
- Obsolete the previous standalone driver RPM

