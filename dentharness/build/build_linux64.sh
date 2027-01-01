#!/bin/sh
# dentasm - Linux x86-64 build: NASM -> ld (PIE, full RELRO, BIND_NOW, NX stack; imports only dlopen/dlsym)
# -> sha256sum + detached gpg signature when a secret key is available.
set -eu
cd "$(dirname "$0")/.."
nasm -f elf64 -DLINUX64 -I. -Isrc src/main.asm -o build/dentasm.o
# -lc: glibc >= 2.34 moved dlopen/dlsym into libc.so.6 (libdl is an empty stub there)
ld -s --gc-sections -z noexecstack -z relro -z now -pie --dynamic-linker /lib64/ld-linux-x86-64.so.2 \
   -o build/dentasm build/dentasm.o -ldl -lc
if command -v ptxas >/dev/null 2>&1; then ptxas -arch=sm_86 src/kernels_sm86.ptx -o /dev/null; fi
(cd build && sha256sum dentasm > dentasm.sha256)
if command -v gpg >/dev/null 2>&1 && gpg --list-secret-keys 2>/dev/null | grep -q '^sec'; then
  gpg --yes --detach-sign --armor build/dentasm
else
  echo "note: no gpg secret key, build/dentasm is unsigned (checksum in build/dentasm.sha256)"
fi
echo "built build/dentasm ($(wc -c < build/dentasm) bytes)"
