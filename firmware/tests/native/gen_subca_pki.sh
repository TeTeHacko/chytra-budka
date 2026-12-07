#!/usr/bin/env bash
# Throwaway PKI for test_subca_chain: a root, budka sub-CAs under it and a
# set of forgeries. Output dir = $1. EC P-256, like the real one.
set -euo pipefail
out=$1
mkdir -p "$out"
cd "$out"

key() { openssl ecparam -name prime256v1 -genkey -noout -out "$1.key" 2>/dev/null; }
ext_ca() {
  printf 'basicConstraints=critical,CA:TRUE%s\nkeyUsage=critical,keyCertSign,cRLSign\nsubjectKeyIdentifier=hash\nauthorityKeyIdentifier=keyid\n%s\n' \
    "${1:+,pathlen:$1}" "${2:-}" >"ext_$$.cnf"
}
ext_leaf() {
  printf 'basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=serverAuth,clientAuth\nsubjectKeyIdentifier=hash\nauthorityKeyIdentifier=keyid\nsubjectAltName=DNS:cb-0a1b2c.test\n' >"ext_$$.cnf"
}
# issue <name> <subject> <issuer> <ext-kind> [pathlen] [extra ext line]
issue() {
  local name=$1 subj=$2 issuer=$3 kind=$4
  key "$name"
  openssl req -new -key "$name.key" -subj "$subj" -out "$name.csr"
  if [ "$kind" = ca ]; then ext_ca "${5:-}" "${6:-}"; else ext_leaf; fi
  openssl x509 -req -in "$name.csr" -CA "$issuer.pem" -CAkey "$issuer.key" \
    -CAcreateserial -days 30 -sha256 -extfile "ext_$$.cnf" -out "$name.pem" 2>/dev/null
  rm -f "$name.csr" "ext_$$.cnf"
}
selfsigned() {
  key "$1"
  openssl req -new -x509 -key "$1.key" -subj "$2" -days 30 -sha256 \
    -addext basicConstraints=critical,CA:TRUE \
    -addext keyUsage=critical,keyCertSign,cRLSign -out "$1.pem"
}

selfsigned root "/CN=Test Root CA"
selfsigned evilroot "/CN=Test Root CA"

issue sub_main "/O=example.com/CN=Chytra Budka Sub-CA" root ca 0 "nameConstraints=permitted;DNS:.home.example"
issue sub_grg "/O=example.com/CN=Chytra Budka Sub-CA garage" root ca 0 "nameConstraints=permitted;DNS:.test"
issue sub_other "/O=example.com/CN=Some Other Sub-CA" root ca 0
issue sub_sneaky "/O=x, CN=Chytra Budka Sub-CA/CN=Sneaky CA" root ca 0
issue mid "/CN=Middle CA" root ca 1
issue sub_deep "/CN=Chytra Budka Sub-CA deep" mid ca 0
issue sub_evil "/CN=Chytra Budka Sub-CA" evilroot ca 0

issue leaf_main "/CN=cb-0a1b2c" sub_main leaf
issue leaf_grg "/CN=cb-0a1b2c" sub_grg leaf
issue leaf_other "/CN=cb-0a1b2c" sub_other leaf
issue leaf_sneaky "/CN=cb-0a1b2c" sub_sneaky leaf
issue leaf_root "/CN=cb-0a1b2c" root leaf
issue leaf_deep "/CN=cb-0a1b2c" sub_deep leaf
issue leaf_evil "/CN=cb-0a1b2c" sub_evil leaf
rm -f ./*.srl

# Every throwaway cert must outlive the run by a day: an expired chain fails
# test_subca_chain as a bare -0x2700 verify error that reads like a firmware
# bug (#241). `make test` regenerates this dir on every run.
for c in ./*.pem; do
  openssl x509 -checkend 86400 -noout -in "$c" >/dev/null || {
    echo "gen_subca_pki: $c expires within a day — -days too short? (#241)" >&2
    exit 1
  }
done
