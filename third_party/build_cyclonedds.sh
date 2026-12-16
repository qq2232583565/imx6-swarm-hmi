#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CDDS_VER="0.10.5"
CDDS_BASE="${ROOT_DIR}/third_party/cyclonedds"
TARBALL="${CDDS_BASE}/cyclonedds-${CDDS_VER}.tar.gz"
SRC_DIR="${CDDS_BASE}/cyclonedds-${CDDS_VER}"
INSTALL_X86="${CDDS_BASE}/install-x86"
INSTALL_ARM="${CDDS_BASE}/install-arm"
TOOLCHAIN="${ROOT_DIR}/cmake/arm-imx6ull-toolchain.cmake"

mkdir -p "${CDDS_BASE}"

if [ ! -d "${SRC_DIR}" ]; then
    echo "[INFO] Downloading Eclipse CycloneDDS ${CDDS_VER} ..."
    if [ ! -f "${TARBALL}" ]; then
        wget -O "${TARBALL}" "https://github.com/eclipse-cyclonedds/cyclonedds/archive/refs/tags/${CDDS_VER}.tar.gz"
    fi
    tar -xzf "${TARBALL}" -C "${CDDS_BASE}"
fi

echo "=== [1/2] Building CycloneDDS ${CDDS_VER} for x86_64 host (libddsc.a + idlc) ==="
cmake -S "${SRC_DIR}" -B "${CDDS_BASE}/build-x86" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="${INSTALL_X86}" \
    -DBUILD_SHARED_LIBS=OFF \
    -DBUILD_IDLC=ON \
    -DBUILD_DDSPERF=OFF \
    -DBUILD_EXAMPLES=OFF \
    -DBUILD_TESTING=OFF \
    -DENABLE_SECURITY=OFF \
    -DENABLE_SSL=OFF \
    -DENABLE_SHM=OFF
cmake --build "${CDDS_BASE}/build-x86" -j"$(nproc)"
cmake --install "${CDDS_BASE}/build-x86"

echo "=== [2/2] Cross-compiling CycloneDDS ${CDDS_VER} for ARM i.MX6ULL (libddsc.a) ==="
cmake -S "${SRC_DIR}" -B "${CDDS_BASE}/build-arm" \
    -DCMAKE_TOOLCHAIN_FILE="${TOOLCHAIN}" \
    -DCMAKE_PREFIX_PATH="${INSTALL_X86}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="${INSTALL_ARM}" \
    -DBUILD_SHARED_LIBS=OFF \
    -DBUILD_IDLC=OFF \
    -DBUILD_DDSPERF=OFF \
    -DBUILD_EXAMPLES=OFF \
    -DBUILD_TESTING=OFF \
    -DENABLE_SECURITY=OFF \
    -DENABLE_SSL=OFF \
    -DENABLE_SHM=OFF \
    -DENABLE_IPV6=OFF
cmake --build "${CDDS_BASE}/build-arm" -j"$(nproc)"
cmake --install "${CDDS_BASE}/build-arm"

echo "=== [VERIFY] Checking generated artifacts ==="
file "${INSTALL_X86}/bin/idlc"
ls -lh "${INSTALL_X86}/lib/libddsc.a" "${INSTALL_ARM}/lib/libddsc.a"
arm-linux-gnueabihf-readelf -h "${INSTALL_ARM}/lib/libddsc.a" 2>/dev/null | grep -E "File:|Machine:" | head -n 6
echo "[OK] CycloneDDS ${CDDS_VER} dual build complete!"
