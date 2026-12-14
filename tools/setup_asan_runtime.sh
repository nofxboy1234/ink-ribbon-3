#!/usr/bin/env bash
#
# Fedora's minimal GCC package ships libasan.so/libubsan.so linker scripts that
# reference runtime packages it does not depend on. This helper downloads those
# packages without root and stages the shared libraries in .asan-runtime/ so
# CMake can point the ASan build at them.
#
# Usage: tools/setup_asan_runtime.sh

set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
dest_dir="${repo_root}/.asan-runtime"
work_dir="$(mktemp -d)"
trap 'rm -rf "${work_dir}"' EXIT

if ! command -v dnf >/dev/null 2>&1 || ! command -v rpm2cpio >/dev/null 2>&1; then
  echo "error: this helper requires Fedora's dnf and rpm2cpio" >&2
  exit 1
fi

(
  cd "${work_dir}"
  dnf -y -q download --destdir "${work_dir}" libasan libubsan
  rpm2cpio libasan-*.x86_64.rpm | cpio -idm --quiet
  rpm2cpio libubsan-*.x86_64.rpm | cpio -idm --quiet
)

mkdir -p "${dest_dir}"
cp "${work_dir}/usr/lib64/libasan.so.8.0.0" "${dest_dir}/"
cp "${work_dir}/usr/lib64/libubsan.so.1.0.0" "${dest_dir}/"
ln -sf libasan.so.8.0.0 "${dest_dir}/libasan.so.8"
ln -sf libasan.so.8.0.0 "${dest_dir}/libasan.so"
ln -sf libubsan.so.1.0.0 "${dest_dir}/libubsan.so.1"
ln -sf libubsan.so.1.0.0 "${dest_dir}/libubsan.so"

echo "Staged sanitizer runtime in ${dest_dir}"
