#!/bin/bash
# 从当前 Debian/Ubuntu 设备导出交叉编译 sysroot，供 Windows 宿主的交叉构建使用。
# 用法：tools/cross/export-sysroot.sh <aarch64|armv7> <输出 tar.gz> [额外 apt 包...]
# 产物已按 Windows 可用性处理：符号链接实体化、/lib 绝对路径改写到 /usr/lib、保留链接期所需静态存根。
set -euo pipefail

ARCH=${1:-}
OUT=${2:-}
shift 2 2>/dev/null || true
if [ -z "$ARCH" ] || [ -z "$OUT" ]; then
  echo "用法: $0 <aarch64|armv7> <输出 tar.gz> [额外 apt 包...]" >&2
  exit 1
fi
case "$ARCH" in
  aarch64) TRIPLE=aarch64-linux-gnu ;;
  armv7)   TRIPLE=arm-linux-gnueabihf ;;
  *) echo "未知架构: $ARCH" >&2; exit 1 ;;
esac

# elcpp 的 Linux 后端实际链接的库 + C++ 运行时开发文件
PKGS="libcairo2-dev libpango1.0-dev libfontconfig1-dev libharfbuzz-dev libx11-dev libxext-dev  
libxrandr-dev libxcursor-dev libxkbcommon-dev libdbus-1-dev libstdc++-13-dev libgcc-13-dev $*"

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
cd "$WORK"

LIST=$(apt-cache depends --recurse --no-recommends --no-suggests --no-conflicts \
  --no-breaks --no-replaces --no-enhances $PKGS 2>/dev/null \
  | grep -E '^[a-zA-Z0-9]' | grep -v ':any' | sort -u)
apt-get download $LIST

mkdir sysroot
for deb in *.deb; do dpkg-deb -x "$deb" sysroot; done
cd sysroot

# 构建用不到：目标机可执行文件、文档、locale、图标与时区数据
rm -rf usr/bin usr/sbin usr/libexec usr/share/doc usr/share/man usr/share/locale \
       usr/share/gettext usr/share/icons usr/share/zoneinfo usr/lib/${TRIPLE}/gconv

# 符号链接实体化：Windows 无法创建符号链接；指向目录的链接（usr-merge 的 /lib）直接丢弃
find . -type l | while read -r link; do
  target=$(readlink -f "$link" 2>/dev/null) || target=""
  if [ -f "$target" ]; then
    cp -L "$link" "$link.copy" && mv -f "$link.copy" "$link"
  else
    rm -f "$link"
  fi
done

# 链接脚本里的 /lib/<triple> 绝对路径改写到 sysroot 内的 /usr/lib/<triple>，避免复制整棵库目录
for script in usr/lib/${TRIPLE}/*.so; do
  [ -f "$script" ] || continue
  [ "$(stat -c %s "$script")" -lt 4096 ] || continue
  sed -i "s#/usr/lib/${TRIPLE}/#@USRLIB@#g; s#/lib/${TRIPLE}/#/usr/lib/${TRIPLE}/#g; s#@USRLIB@#/usr/lib/${TRIPLE}/#g" "$script"
done

# 动态链接器仍按 /lib 查找，补一份副本
mkdir -p lib
cp -f usr/lib/${TRIPLE}/ld-linux-*.so.* lib/ 2>/dev/null || true

cd ..
tar --hard-dereference -czf "$OUT" -C sysroot .
echo "已导出: $OUT ($(du -h "$OUT" | cut -f1))"
