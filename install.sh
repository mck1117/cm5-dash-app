#!/bin/bash
#
# Build the dash on this Pi and install it: the same .deb deploy.sh cross-compiles, built
# natively instead. Needs the toolchain, -dev packages and npm, so the -dash-dev image (cm5-dash-os);
# the car's image has neither, and gets the package from deploy.sh or the image build.
#
# Usage, as the user that owns this checkout (not root; it uses sudo where it needs to):
#   ./install.sh
#
# Builds RelWithDebInfo in build-release/ (separate from a Debug build/ used for development),
# packages it (cmake/packaging.cmake) and installs that with dpkg, which enables and (re)starts
# dash.service. Which config it runs is set in /etc/default/raydash (RAYDASH_CONFIG).

set -euo pipefail

die() { echo "ERROR: $*" >&2; exit 1; }

[[ $# -eq 0 ]] || die "usage: $0 (the config is chosen in /etc/default/raydash)"
[[ $EUID -ne 0 ]] || die "run as the user that owns the checkout, not root (it uses sudo itself)"

APP_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="${APP_DIR}/build-release"

echo "Building in ${BUILD_DIR} ..."
cmake -S "${APP_DIR}" -B "${BUILD_DIR}" -DPLATFORM=DRM -DCMAKE_BUILD_TYPE=RelWithDebInfo -DRAYDASH_WEB=ON
cmake --build "${BUILD_DIR}" -j"$(nproc)" --target raydash raydash-web

echo ""
echo "Packaging ..."
rm -f "${BUILD_DIR}"/raydash_*.deb
(cd "${BUILD_DIR}" && cpack --config CPackConfig.cmake)

echo ""
echo "Installing ..."
sudo dpkg -i "${BUILD_DIR}"/raydash_*.deb

echo ""
echo "Done. 'systemctl status dash' / 'journalctl -u dash -f' to check on it."
