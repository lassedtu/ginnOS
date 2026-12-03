#!/bin/sh
# usage: sign.sh <index.conf> [<private key>]
#
# sign the package index: ECDSA P-256 over SHA-256, in DER, into
# <index.conf>.sig. librat checks it with the public keys in
# /etc/rat/keys (src/lib/rat/signature.c). the key is
# ~/.config/ginnos/rat-signing-key.pem unless a key is given; never put
# it in git. the script checks the signature with the public key of the
# private key before it stops.
set -eu

index="${1:?usage: sign.sh <index.conf> [<private key>]}"
key="${2:-$HOME/.config/ginnos/rat-signing-key.pem}"

if [ ! -f "$key" ]; then
    echo "sign: no signing key at $key (tools/rat/newkey.sh makes one)" >&2
    exit 1
fi
openssl dgst -sha256 -sign "$key" -out "$index.sig.new" "$index"
public="$(mktemp)"
trap 'rm -f "$public" "$index.sig.new"' EXIT
openssl ec -in "$key" -pubout -out "$public" 2>/dev/null
openssl dgst -sha256 -verify "$public" -signature "$index.sig.new" "$index" >/dev/null
mv "$index.sig.new" "$index.sig"
echo "sign: $index.sig"
