#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"

COMPOSE_FILES=(-f docker-compose.yml)
if [ -e /dev/kvm ]; then
  COMPOSE_FILES+=(-f docker-compose.kvm.yml)
  KVM_STATUS="enabled (/dev/kvm detected)"
else
  KVM_STATUS="fallback TCG (/dev/kvm not found)"
fi

case "${1:-up}" in
  up)
    echo "[syslab] Starting environment (KVM: ${KVM_STATUS})..."
    docker compose "${COMPOSE_FILES[@]}" up -d --build
    echo "[syslab] Ready! Enter container with: ./scripts/syslab.sh enter"
    ;;
  enter|shell)
    exec docker exec -it linux-sys-lab bash
    ;;
  down)
    docker compose "${COMPOSE_FILES[@]}" down
    ;;
  rebuild)
    docker compose "${COMPOSE_FILES[@]}" build --no-cache
    ;;
  *)
    echo "Usage: $0 {up|enter|down|rebuild}"
    exit 1
    ;;
esac
