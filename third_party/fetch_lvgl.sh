#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TARGET_DIR="${SCRIPT_DIR}/lvgl"
LOCAL_CACHE="${HOME}/wokespace/imx6-edge-gw/third_party/lvgl"
VER="8.3.11"
TARBALL="v${VER}.tar.gz"
URL="https://github.com/lvgl/lvgl/archive/refs/tags/${TARBALL}"

if [[ -f "${TARGET_DIR}/lvgl.h" && -d "${TARGET_DIR}/src" ]]; then
    echo "[OK] LVGL ${VER} already exists in ${TARGET_DIR}"
    exit 0
fi

if [[ -f "${LOCAL_CACHE}/lvgl.h" && -d "${LOCAL_CACHE}/src" ]]; then
    echo "[INFO] Reusing local LVGL ${VER} from ${LOCAL_CACHE} ..."
    cp -a "${LOCAL_CACHE}" "${TARGET_DIR}"
    ls -lh "${TARGET_DIR}/lvgl.h"
    echo "[OK] LVGL ${VER} ready (reused locally)."
    exit 0
fi

mkdir -p "${TARGET_DIR}"
TMP_TAR="${TARGET_DIR}/${TARBALL}"

echo "[INFO] Downloading LVGL ${VER} from ${URL} ..."
if command -v wget >/dev/null 2>&1; then
    wget -O "${TMP_TAR}" "${URL}"
elif command -v curl >/dev/null 2>&1; then
    curl -fL --retry 3 -o "${TMP_TAR}" "${URL}"
else
    echo "[ERR] Neither wget nor curl found." >&2
    exit 1
fi

tar -xzf "${TMP_TAR}" --strip-components=1 -C "${TARGET_DIR}"
rm -f "${TMP_TAR}"
ls -lh "${TARGET_DIR}/lvgl.h"
echo "[OK] LVGL ${VER} ready."