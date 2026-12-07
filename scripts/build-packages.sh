#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "${ROOT_DIR}"

VERSION="1.0.0"
PKG_NAME="libfprint-2-tod1-synaptics-hp"

mkdir -p releases

echo "=== 1. Meson Release Build & Unit Tests ==="
rm -rf build-rel
meson setup build-rel --buildtype=release
ninja -C build-rel
meson test -C build-rel --verbose

echo "=== 2. Building .deb ==="
dpkg-buildpackage -us -uc -b
mv "../${PKG_NAME}_${VERSION}-1_amd64.deb" releases/
rm -f "../${PKG_NAME}_${VERSION}-1"*
rm -rf obj-* debian/.debhelper debian/${PKG_NAME} debian/files debian/*.substvars debian/debhelper-build-stamp

echo "=== 3. Building .rpm ==="
mkdir -p build-rpm/{BUILD,RPMS,SOURCES,SPECS,SRPMS,BUILDROOT}
tar --transform="s,^\\.,${PKG_NAME}-${VERSION}," -czf "build-rpm/SOURCES/${PKG_NAME}-${VERSION}.tar.gz" \
  ./meson.build ./meson_options.txt ./README.md ./debian/copyright ./src ./tests ./udev ./systemd
cp rpm/${PKG_NAME}.spec build-rpm/SPECS/
rpmbuild -bb --nodeps --define "_topdir ${ROOT_DIR}/build-rpm" --define "debug_package %{nil}" \
  "build-rpm/SPECS/${PKG_NAME}.spec"
cp build-rpm/RPMS/x86_64/*.rpm releases/
rm -rf build-rpm

echo "=== 4. Building Portable .zip Bundle ==="
STAGE="build-zip/${PKG_NAME}-${VERSION}-linux-x86_64"
rm -rf build-zip
mkdir -p "${STAGE}/scripts"
cp build-rel/src/libfprint-2-tod1-synaptics-hp.so "${STAGE}/"
strip --strip-unneeded "${STAGE}/libfprint-2-tod1-synaptics-hp.so"
cp udev/60-synaptics-hp-tod.rules "${STAGE}/"
cp systemd/10-synaptics-hp-tod.conf "${STAGE}/"
cp scripts/install.sh scripts/uninstall.sh "${STAGE}/scripts/"
cp README.md LICENSE "${STAGE}/"
python3 - <<PY
import os, zipfile
stage_parent = "build-zip"
out_zip = "releases/${PKG_NAME}-${VERSION}-linux-x86_64.zip"
with zipfile.ZipFile(out_zip, "w", zipfile.ZIP_DEFLATED) as zf:
    for root, _, files in os.walk(stage_parent):
        for fn in sorted(files):
            p = os.path.join(root, fn)
            zf.write(p, os.path.relpath(p, stage_parent))
PY
rm -rf build-zip build-rel

echo "=== 5. Updating SHA256SUMS ==="
(cd releases && sha256sum *.deb *.rpm *.zip *.exe > SHA256SUMS 2>/dev/null || sha256sum *.deb *.rpm *.zip > SHA256SUMS)
ls -lh releases/
