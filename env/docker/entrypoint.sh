#!/usr/bin/env bash
set -euo pipefail

mkdir -p /run/sshd /opt/lab-vm/x86_64 /opt/lab-vm/arm64 /opt/lab-vm/keys /opt/lab-vm/run

# First-run seed: populate persistent /opt/lab-vm volume from baked-in seed assets
if [ -d /opt/lab-vm-seed/x86_64 ] && [ ! -f /opt/lab-vm/x86_64/base.qcow2 ]; then
  echo "[syslab] Initializing QEMU target assets into /opt/lab-vm ..."
  cp -a /opt/lab-vm-seed/x86_64/. /opt/lab-vm/x86_64/
  chmod 444 /opt/lab-vm/x86_64/base.qcow2
fi
if [ -d /opt/lab-vm-seed/keys ] && [ ! -f /opt/lab-vm/keys/lab_vm_ed25519 ]; then
  cp -a /opt/lab-vm-seed/keys/. /opt/lab-vm/keys/
  chmod 600 /opt/lab-vm/keys/lab_vm_ed25519
fi

# Start SSH server for VS Code Remote-SSH / multi-terminal access
ssh-keygen -A >/dev/null 2>&1 || true
/usr/sbin/sshd

exec "$@"
