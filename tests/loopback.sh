#!/bin/bash
set -eu
cd "${GRENVILLE_BIN:-$(dirname "$0")/../zig-out/bin}"
clients=${1:-1}
[[ $clients =~ ^[1-9]$ ]] || exit 2
certs=$(mktemp -d)
host=
guests=()
cleanup() {
 if [[ -n ${host:-} ]]; then kill "$host" "${guests[@]}" 2>/dev/null || true; fi
 rm -rf -- "$certs"
}
trap cleanup EXIT
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 1 \
 -subj /CN=localhost -addext 'subjectAltName=DNS:localhost,IP:127.0.0.1' \
 -keyout "$certs/key.pem" -out "$certs/cert.pem"
common=(--headless --threaded --autoplay --clients "$clients" --port 45382)
./grenville "${common[@]}" --host --history-base "$certs/host-match" --cert "$certs/cert.pem" --key "$certs/key.pem" &
host=$!
sleep .3
for ((i=0; i<clients; i++)); do
 ./grenville "${common[@]}" --connect 127.0.0.1 --ca "$certs/cert.pem" &
 guests+=($!)
done
for pid in "${guests[@]}"; do wait "$pid"; done
wait "$host"
host=
