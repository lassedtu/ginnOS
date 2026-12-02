#!/bin/sh
# usage: newkey.sh <key id>
#
# make the key that signs the package index: a P-256 private key at
# ~/.config/ginnos/rat-signing-key.pem (mode 0600, never in git), and its
# public key at tools/ext2/rootfs/etc/rat/keys/<key id>.pem, which goes
# into every image. keep a copy of the private key in a safe place: a new
# key needs a new image, because the images that exist only know the old
# one. the script does not replace a key that is there.
set -eu

id="${1:?usage: newkey.sh <key id>}"
case "$id" in
*[!a-z0-9-]* | "") echo "newkey: the id is letters a-z, digits and '-'" >&2; exit 2 ;;
esac
tools="$(cd "$(dirname "$0")/.." && pwd)"
private="$HOME/.config/ginnos/rat-signing-key.pem"
public="$tools/ext2/rootfs/etc/rat/keys/$id.pem"

if [ -e "$private" ]; then
    echo "newkey: $private is there already; it is not replaced" >&2
    exit 1
fi
mkdir -p "$(dirname "$private")" "$(dirname "$public")"
umask 077
openssl ecparam -name prime256v1 -genkey -noout -out "$private"
umask 022
openssl ec -in "$private" -pubout -out "$public" 2>/dev/null
echo "newkey: the private key is $private; keep a copy in a safe place"
echo "newkey: the public key is $public; commit it"
