#!/bin/bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")" && pwd)"
SDK_IMAGE="${FUNKEY_SDK_IMAGE:-funkey-sdk:2.3.0}"

echo "==> Cross-compiling fbrec and ui_toast via $SDK_IMAGE..."
docker run --platform linux/amd64 --rm \
    -v "$ROOT_DIR:/workspace" \
    -w /workspace/src \
    "$SDK_IMAGE" \
    bash -c "source /opt/funkey-sdk/environment-setup && make clean all"

cp -f "$ROOT_DIR/src/fbrec" "$ROOT_DIR/opk_build/fbrec"
cp -f "$ROOT_DIR/src/ui_toast" "$ROOT_DIR/opk_build/ui_toast"
chmod +x "$ROOT_DIR/opk_build/fbrec" "$ROOT_DIR/opk_build/ui_toast" "$ROOT_DIR/opk_build/screenrec.sh"

mkdir -p "$ROOT_DIR/output"
rm -f "$ROOT_DIR/output/screenrec_funkey-s.opk"

echo "==> Packaging output/screenrec_funkey-s.opk..."
mksquashfs "$ROOT_DIR/opk_build/"* "$ROOT_DIR/output/screenrec_funkey-s.opk" \
    -all-root -noappend -no-exports -no-xattrs -comp gzip

ls -lh "$ROOT_DIR/output/screenrec_funkey-s.opk"
