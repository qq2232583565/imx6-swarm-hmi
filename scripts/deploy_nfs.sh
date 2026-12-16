#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
NFS_DST="/home/cxl/nfs_root/imx6-swarm-hmi"

mkdir -p "${NFS_DST}/choreography"
cp -f "${ROOT_DIR}/build-arm/swarm_node" "${NFS_DST}/swarm_node"
cp -f "${ROOT_DIR}/choreography/"*.json "${NFS_DST}/choreography/"
chmod +x "${NFS_DST}/swarm_node"

ls -lh "${NFS_DST}/swarm_node" "${NFS_DST}/choreography/"
echo "[OK] Deployed ARM swarm_node & choreography scripts to ${NFS_DST}"