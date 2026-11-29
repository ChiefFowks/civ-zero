#!/bin/sh
# Builds the store package (.deb). Run it ON THE CARDPUTERZERO (so the program matches its CPU):
#   MAINTAINER="Your Name <you@example.com>" sh packaging/build-deb.sh
# Result: build/civ-zero_<version>_<arch>.deb
set -e
cd "$(dirname "$0")/.."
: "${MAINTAINER:?Set MAINTAINER, e.g. MAINTAINER=\"Your Name <you@example.com>\"}"
PKG=civ-zero
VER=$(sed -n 's/.*"version": *"\([^"]*\)".*/\1/p' packaging/app-builder.json | head -1)
ARCH=${ARCH:-$(dpkg --print-architecture)}
make build/civ-zero
ROOT=build/deb/${PKG}_${VER}_${ARCH}
rm -rf "$ROOT"
mkdir -p "$ROOT/DEBIAN" "$ROOT/usr/share/APPLaunch/bin" "$ROOT/usr/share/APPLaunch/applications" "$ROOT/usr/share/APPLaunch/share/images"
install -m 0755 build/civ-zero "$ROOT/usr/share/APPLaunch/bin/civ-zero"
install -m 0644 packaging/icon.png "$ROOT/usr/share/APPLaunch/share/images/civ-zero.png"
install -m 0644 packaging/civ-zero.desktop "$ROOT/usr/share/APPLaunch/applications/civ-zero.desktop"
install -m 0755 packaging/postinst "$ROOT/DEBIAN/postinst"
printf '#!/bin/sh\nexit 0\n' > "$ROOT/DEBIAN/prerm"; chmod 0755 "$ROOT/DEBIAN/prerm"
SIZE=$(du -sk "$ROOT/usr" | cut -f1)
cat > "$ROOT/DEBIAN/control" <<CTL
Package: $PKG
Version: $VER
Section: games
Priority: optional
Architecture: $ARCH
Maintainer: $MAINTAINER
Installed-Size: $SIZE
Description: Civ Zero - an autonomous civilization for the CardputerZero
 Grow a civilization from the Stone Age to the brink of the Singularity and meet
 your neighbours' civilizations over Bluetooth LE and LoRa.
CTL
dpkg-deb --root-owner-group --build "$ROOT" "build/${PKG}_${VER}_${ARCH}.deb"
echo; echo "Built build/${PKG}_${VER}_${ARCH}.deb"; dpkg-deb -I "build/${PKG}_${VER}_${ARCH}.deb" | head -12
