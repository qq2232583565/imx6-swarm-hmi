#!/usr/bin/env bash
set -euo pipefail
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
NFS_DIR="${HOME}/nfs_root/imx6-swarm-hmi"
mkdir -p "${NFS_DIR}"
cp "${ROOT_DIR}/build-arm/swarm_node" "${NFS_DIR}/"
chmod +x "${NFS_DIR}/swarm_node"
ls -lh "${NFS_DIR}/swarm_node"
echo "[OK] Deployed to ${NFS_DIR} (Board path: /mnt/nfs/imx6-swarm-hmi/)"
