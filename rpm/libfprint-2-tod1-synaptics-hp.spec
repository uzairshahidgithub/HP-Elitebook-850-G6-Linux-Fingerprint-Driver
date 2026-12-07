%{!?_udevrulesdir:%global _udevrulesdir /usr/lib/udev/rules.d}
%{!?_unitdir:%global _unitdir /usr/lib/systemd/system}
%if "%{_sharedstatedir}" == "/usr/com"
%global _sharedstatedir /var/lib
%endif

Name:           libfprint-2-tod1-synaptics-hp
Version:        1.0.0
Release:        1%{?dist}
Summary:        Synaptics Validity / FS7600 HP fingerprint driver for libfprint TOD

License:        GPL-3.0-or-later and LGPL-2.1-or-later
URL:            https://github.com/uzairshahidgithub/HP-Elitebook-850-G6-Linux-Fingerprint-Driver
Source0:        %{name}-%{version}.tar.gz

BuildRequires:  gcc
BuildRequires:  meson >= 0.60
BuildRequires:  ninja-build
BuildRequires:  pkgconfig(gio-unix-2.0)
BuildRequires:  pkgconfig(glib-2.0)
BuildRequires:  pkgconfig(gusb)
BuildRequires:  pkgconfig(libcrypto)
BuildRequires:  pkgconfig(libfprint-2-tod-1) >= 1.90
BuildRequires:  pkgconfig(libfprint-2) >= 1.90

Requires:       fprintd >= 1.90
Requires:       libfprint-2-tod1 >= 1.90
Conflicts:      open-fprintd
Conflicts:      python3-validity

%description
Native C shared driver module (libfprint-2-tod1) for Synaptics Validity
(06CB:00B7, 06CB:009A, 138A:0090, 138A:0097, 138A:009D, 138A:00AB) and
HP EliteBook 840 G8 Synaptics FS7600 Tudor USB fingerprint readers
(06CB:00C0, 06CB:00C4, 06CB:00D8, 06CB:00DF, 06CB:00E9, 06CB:00F0,
06CB:0103, 06CB:0104, 06CB:0106) for GNOME Settings, XFCE, KDE, and PAM.

%prep
%setup -q -n %{name}-%{version}

%build
meson setup rpm_build \
  --prefix=%{_prefix} \
  --libdir=%{_libdir} \
  --buildtype=release \
  -Dtod_driver_dir=%{_libdir}/libfprint-2/tod-1 \
  -Dudev_rules_dir=%{_udevrulesdir} \
  -Dsystemd_unit_dir=%{_unitdir}
meson compile -C rpm_build

%install
DESTDIR="%{buildroot}" meson install -C rpm_build --no-rebuild
install -d -m 0700 "%{buildroot}%{_sharedstatedir}/synaptics-hp-tod"
install -D -m 0644 README.md "%{buildroot}%{_datadir}/doc/%{name}/README.md"
install -D -m 0644 debian/copyright "%{buildroot}%{_datadir}/licenses/%{name}/copyright"
strip --strip-unneeded "%{buildroot}%{_libdir}/libfprint-2/tod-1/libfprint-2-tod1-synaptics-hp.so"

%check
meson test -C rpm_build --print-errorlogs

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
if [ $1 -eq 0 ]; then
    if [ -x /usr/bin/udevadm ]; then
        /usr/bin/udevadm control --reload-rules >/dev/null 2>&1 || :
    fi
    if [ -d /run/systemd/system ]; then
        /usr/bin/systemctl daemon-reload >/dev/null 2>&1 || :
        /usr/bin/systemctl try-restart fprintd.service >/dev/null 2>&1 || :
    fi
fi

%files
%{_datadir}/licenses/%{name}/copyright
%{_datadir}/doc/%{name}/README.md
%{_libdir}/libfprint-2/tod-1/libfprint-2-tod1-synaptics-hp.so
%{_udevrulesdir}/60-synaptics-hp-tod.rules
%{_unitdir}/fprintd.service.d/10-synaptics-hp-tod.conf
%dir %attr(0700,root,root) %{_sharedstatedir}/synaptics-hp-tod
