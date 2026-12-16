#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
b=out/mesa-arm64
mkdir -p "$b/include"
for d in EGL GLES2 KHR;do cp -r /usr/include/$d "$b/include/";done
sed -e '/#include <stdio.h>/c\#include <stddef.h>\nextern int dprintf(int,const char *,...);' -e '/#include <string.h>/c\extern char *strstr(const char*,const char*);\nextern size_t strlen(const char*);' -e '/#include <stdlib.h>/d' -e 's/fprintf(stderr,/dprintf(2,/g' display/stress/tunnel.c > "$b/tunnel.c"
cc=toolchains/clang-r416183b/bin
"$cc/clang" --target=aarch64-linux-gnu -ffreestanding -DEGL_NO_PLATFORM_SPECIFIC_TYPES -I"$b/include" -O2 -Wall -Werror -fPIC -c "$b/tunnel.c" -o "$b/tunnel.o"
"$cc/ld.lld" -shared -z defs -z relro -z now -L"$b/usr/lib/aarch64-linux-gnu" "$b/tunnel.o" -l:libEGL.so.1 -l:libGLESv2.so.2 -l:libc.so.6 -o "$b/libtunnel.so"
file "$b/libtunnel.so"
