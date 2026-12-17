#!/bin/bash
#
# Cross-compile the dash on this (x86) machine, package it as a .deb, and install it on a Pi
# over ssh. Nothing is built on the Pi: it needs no checkout or toolchain, only the runtime
# libraries the OS image already has.
#
# Usage:
#   ./deploy.sh <host>              e.g. ./deploy.sh pi@10.0.50.32
#   ./deploy.sh --package-only      build the .deb and stop (for an image build, say)
#
# Needs clang, lld and npm (for the web interface, web/) here, plus an arm64 sysroot: the stage3-dash-dev rootfs of a cm5-dash-os
# build, found next to this repo by default, or wherever RPI_SYSROOT points (see
# cmake/aarch64-rpi.cmake).
#
# The package (cmake/packaging.cmake) installs /usr/bin/raydash, its resources under
# /usr/share/raydash, the web interface, and dash.service and raydash-web.service, which it
# enables and (re)starts. Which config the
# service runs is set on the Pi in /etc/default/raydash (RAYDASH_CONFIG).
#
# With the dash's read-only root, what dpkg installs on a running Pi lasts until the next reboot
# unless dev mode is on (dash-dev, in cm5-dash-os).

set -euo pipefail

die() { echo "ERROR: $*" >&2; exit 1; }

[[ $# -eq 1 ]] || die "usage: $0 <host> | --package-only"
HOST="$1"

APP_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="${APP_DIR}/build-aarch64"

echo "Cross-compiling in ${BUILD_DIR} ..."
cmake -S "${APP_DIR}" -B "${BUILD_DIR}" \
    -DCMAKE_TOOLCHAIN_FILE="${APP_DIR}/cmake/aarch64-rpi.cmake" \
    -DPLATFORM=DRM \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DRAYDASH_WEB=ON
cmake --build "${BUILD_DIR}" -j"$(nproc)" --target raydash raydash-web

echo ""
echo "Packaging ..."
rm -f "${BUILD_DIR}"/raydash_*.deb
(cd "${BUILD_DIR}" && cpack --config CPackConfig.cmake)
DEB="$(ls "${BUILD_DIR}"/raydash_*.deb)"

if [[ "${HOST}" == --package-only ]]; then
    echo "${DEB}"
    exit 0
fi

echo ""
echo "Installing $(basename "${DEB}") on ${HOST} ..."
scp "${DEB}" "${HOST}:/tmp/"
# -t: sudo may need to ask for the password
ssh -t "${HOST}" "sudo dpkg -i /tmp/$(basename "${DEB}") && rm /tmp/$(basename "${DEB}")"

echo ""
echo "Done. 'ssh ${HOST} journalctl -u dash -f' to check on it."
