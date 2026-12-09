#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
RELEASE_DIR="${ROOT_DIR}/releases"
PACKAGE="fingerprint-driver-hardware"
VERSION="2.9.7"

mkdir -p "${RELEASE_DIR}"

echo "=== Building combined .deb (app + TOD driver) ==="
(
  cd "${ROOT_DIR}"
  dpkg-buildpackage -us -uc -b
)
mv -f "${ROOT_DIR}/../${PACKAGE}_${VERSION}-1_amd64.deb" "${RELEASE_DIR}/"

echo "=== Building combined .rpm (app + TOD driver) ==="
RPM_TOP="$(mktemp -d /tmp/fingerprint-driver-hardware-rpm.XXXXXX)"
mkdir -p "${RPM_TOP}"/{BUILD,RPMS,SOURCES,SPECS,SRPMS,BUILDROOT}
tar -C "${ROOT_DIR}" \
  --transform="s,^,${PACKAGE}-${VERSION}/," \
  -czf "${RPM_TOP}/SOURCES/${PACKAGE}-${VERSION}.tar.gz" \
  meson.build meson_options.txt app src tests udev systemd README.md debian/copyright
cp "${ROOT_DIR}/app/packaging/rpm/${PACKAGE}.spec" "${RPM_TOP}/SPECS/"
rpmbuild -bb --nodeps \
  --define "_topdir ${RPM_TOP}" \
  --define "debug_package %{nil}" \
  "${RPM_TOP}/SPECS/${PACKAGE}.spec"
cp "${RPM_TOP}/RPMS/"*"/${PACKAGE}-${VERSION}-1."* "${RELEASE_DIR}/"

echo "=== Checking combined package metadata ==="
dpkg-deb -f "${RELEASE_DIR}/${PACKAGE}_${VERSION}-1_amd64.deb" Package Version Architecture Depends Conflicts Replaces Provides
rpm --dbpath /tmp -qp --info "${RELEASE_DIR}/${PACKAGE}-${VERSION}-1.x86_64.rpm"
rpm --dbpath /tmp -qp --requires "${RELEASE_DIR}/${PACKAGE}-${VERSION}-1.x86_64.rpm"

echo "=== Removing superseded standalone package artifacts ==="
rm -f \
  "${RELEASE_DIR}/fingerprint-driver-hardware_1.0.0-1_amd64.deb" \
  "${RELEASE_DIR}/fingerprint-driver-hardware-1.0.0-1.x86_64.rpm" \
  "${RELEASE_DIR}/libfprint-2-tod1-synaptics-hp_1.0.0-1_amd64.deb" \
  "${RELEASE_DIR}/libfprint-2-tod1-synaptics-hp-1.0.0-1.x86_64.rpm" \
  "${RELEASE_DIR}/libfprint-2-tod1-synaptics-hp-1.0.0-linux-x86_64.zip"
(
  cd "${RELEASE_DIR}"
  sha256sum *.deb *.rpm *.exe > SHA256SUMS
)

echo "Built the unified ${PACKAGE} packages in ${RELEASE_DIR}"

