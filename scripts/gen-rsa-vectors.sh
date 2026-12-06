#!/usr/bin/env bash
# RSA-size vectors for the card's modular-arithmetic engine (docs/ED25519.md):
# for each certificate of cache.nixos.org's chain that an RSA key signed,
#
#   RSA <bits> <issuer's n> <signature s> <s^65537 mod n>
#
# in big-endian hex, the last from openssl's own RSA public operation with no
# padding (pkeyutl -verifyrecover): the host's answer, not ours (D7).
#
#   gen-rsa-vectors.sh            tests/vectors/rsa/*.pem -> tests/vectors/rsa.txt
#   gen-rsa-vectors.sh --capture  fetch the chain first (the network), and replace
#                                 the PEMs
#
# The PEMs are read in name order, each certificate signed by the next one's
# key; `openssl verify` (dates not checked) must accept the chain before any
# line is written. --capture takes the chain from `openssl s_client` and the
# root that signed its last certificate from the cacert of flake.lock's
# nixpkgs; each PEM's first line says where and when it came from.
set -euo pipefail
cd "$(dirname "$0")/.."

DIR=tests/vectors/rsa
OUT=tests/vectors/rsa.txt
HOST=cache.nixos.org
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

cn() { # the CN of a certificate's subject or issuer (-subject / -issuer)
    openssl x509 -in "$1" -noout "$2" -nameopt RFC2253 | sed -n 's/.*CN=\([^,]*\).*/\1/p'
}

split_pems() { # split_pems <file> <prefix>: one file per certificate
    awk -v p="$2" '/-----BEGIN CERTIFICATE-----/ { f = sprintf("%s%03d.pem", p, n++) }
                   f { print > f } /-----END CERTIFICATE-----/ { close(f); f = "" }' "$1"
}

capture() {
    local when chain root last i c name bundle issuer
    when=$(date -u +%Y-%m-%dT%H:%MZ)
    openssl s_client -connect "$HOST:443" -servername "$HOST" -showcerts \
        < /dev/null > "$tmp/s_client.txt" 2> /dev/null
    split_pems "$tmp/s_client.txt" "$tmp/chain-"
    chain=("$tmp"/chain-*.pem)
    [ "${#chain[@]}" -ge 2 ] || { echo "capture: ${#chain[@]} certificate(s) from $HOST" >&2; exit 1; }

    last=${chain[-1]}
    issuer=$(openssl x509 -in "$last" -noout -issuer -nameopt RFC2253)
    bundle=$(nix build --inputs-from . nixpkgs#cacert --no-link --print-out-paths)
    split_pems "$bundle/etc/ssl/certs/ca-bundle.crt" "$tmp/ca-"
    root=
    for c in "$tmp"/ca-*.pem; do
        if [ "$(openssl x509 -in "$c" -noout -subject -nameopt RFC2253)" = "subject=${issuer#issuer=}" ]; then
            root=$c; break
        fi
    done
    [ -n "$root" ] || { echo "capture: no '$issuer' in $bundle" >&2; exit 1; }

    rm -f "$DIR"/*.pem
    mkdir -p "$DIR"
    i=0
    for c in "${chain[@]}" "$root"; do
        name=$(cn "$c" -subject | tr -c 'A-Za-z0-9.\n' '-')
        if [ "$c" = "$root" ]; then
            echo "# The issuer of the chain's last certificate, from ${bundle#/nix/store/*-} (flake.lock's nixpkgs), $when"
        else
            echo "# $HOST:443, certificate $i of \`openssl s_client -showcerts\`, $when"
        fi > "$DIR/$i-$name.pem"
        openssl x509 -in "$c" >> "$DIR/$i-$name.pem"
        i=$((i + 1))
    done
    echo "captured $i certificates into $DIR/"
}

hex() { od -An -tx1 -v "$1" | tr -d ' \n'; }

generate() {
    local pems i cert issuer bits n off hl len sig rec rows=0 lines=()
    pems=("$DIR"/*.pem)
    [ "${#pems[@]}" -ge 2 ] || { echo "no chain in $DIR (run with --capture)" >&2; exit 1; }

    # The chain is what it says: each signature checks with the next one's key.
    local untrusted=()
    if [ "${#pems[@]}" -gt 2 ]; then
        cat "${pems[@]:1:${#pems[@]}-2}" > "$tmp/untrusted.pem"
        untrusted=(-untrusted "$tmp/untrusted.pem")
    fi
    openssl verify -no_check_time -CAfile "${pems[-1]}" "${untrusted[@]}" "${pems[0]}" \
        > "$tmp/verify.txt"
    grep -q ': OK$' "$tmp/verify.txt" || { cat "$tmp/verify.txt" >&2; exit 1; }

    for ((i = 0; i + 1 < ${#pems[@]}; i++)); do
        cert=${pems[i]} issuer=${pems[i + 1]}
        openssl x509 -in "$issuer" -noout -text > "$tmp/issuer.txt"
        if ! grep -q 'Public Key Algorithm: rsaEncryption' "$tmp/issuer.txt"; then
            echo "skip ${cert##*/}: its issuer's key is not RSA"
            continue
        fi
        grep -q 'Exponent: 65537 (0x10001)' "$tmp/issuer.txt" \
            || { echo "${issuer##*/}: exponent is not 65537" >&2; exit 1; }
        bits=$(sed -n 's/.*Public-Key: (\([0-9]*\) bit).*/\1/p' "$tmp/issuer.txt")
        n=$(openssl x509 -in "$issuer" -noout -modulus | sed 's/^Modulus=//' | tr 'A-F' 'a-f')
        [ "${#n}" -eq $((bits / 4)) ] || { echo "${issuer##*/}: n is ${#n} hex digits" >&2; exit 1; }
        openssl x509 -in "$issuer" -noout -pubkey > "$tmp/pub.pem"

        # The signature: the certificate's last BIT STRING, after its unused-bits byte.
        openssl x509 -in "$cert" -outform DER -out "$tmp/cert.der"
        read -r off hl len < <(openssl asn1parse -inform DER -in "$tmp/cert.der" \
            | sed -n 's/^ *\([0-9]*\):d=1 *hl=\([0-9]*\) *l= *\([0-9]*\) prim: BIT STRING.*/\1 \2 \3/p' | tail -1)
        tail -c +$((off + hl + 2)) "$tmp/cert.der" | head -c $((len - 1)) > "$tmp/sig.bin"
        sig=$(hex "$tmp/sig.bin")
        [ "${#sig}" -eq $((bits / 4)) ] || { echo "${cert##*/}: s is ${#sig} hex digits" >&2; exit 1; }

        openssl pkeyutl -verifyrecover -pubin -inkey "$tmp/pub.pem" \
            -pkeyopt rsa_padding_mode:none -in "$tmp/sig.bin" -out "$tmp/rec.bin"
        rec=$(hex "$tmp/rec.bin")
        [ "${#rec}" -eq $((bits / 4)) ] || { echo "${cert##*/}: s^e is ${#rec} hex digits" >&2; exit 1; }
        # A PKCS #1 v1.5 block, as a correct s^65537 mod n must be.
        case $rec in 0001ffffffff*) ;; *) echo "${cert##*/}: s^e is not a PKCS #1 block" >&2; exit 1 ;; esac

        lines+=("# ${cert##*/}, signed by ${issuer##*/}")
        lines+=("RSA $bits $n $sig $rec")
        rows=$((rows + 1))
        echo "${cert##*/}: RSA-$bits, signed by ${issuer##*/}"
    done
    [ "$rows" -gt 0 ] || { echo "no RSA-signed certificate in $DIR" >&2; exit 1; }

    {
        echo "# RSA-size vectors for the card's engine (docs/ED25519.md), made by"
        echo "# scripts/gen-rsa-vectors.sh with $(openssl version | cut -d' ' -f1-2)."
        echo "# $HOST's chain as it served it at $(sed -n '1s/.*, //p' "${pems[0]}") ($DIR/, its root"
        echo "# from nixpkgs' cacert)."
        echo "# For each certificate signed by an RSA key: RSA <bits> <issuer's n>"
        echo "# <signature s> <s^65537 mod n>, big-endian hex; the last is openssl's"
        echo "# \`pkeyutl -verifyrecover -pkeyopt rsa_padding_mode:none\`."
        printf '%s\n' "${lines[@]}"
    } > "$OUT"
    echo "wrote $OUT: $rows RSA lines"
}

case "${1:-}" in
    --capture) capture; generate ;;
    "") generate ;;
    *) sed -n '2,18p' "$0" >&2; exit 2 ;;
esac
