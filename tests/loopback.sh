#!/bin/bash
set -eu
certs="${FIELDWORK:-$HOME/code/Fieldwork}/build/release/local-net"
cd "$(dirname "$0")/../build"
clients=${1:-1}
[[ $clients =~ ^[1-9]$ ]] || exit 2
common=(--headless --autoplay --clients "$clients" --port 45382)
./grenville "${common[@]}" --host --cert "$certs/cert.pem" --key "$certs/key.pem" &
host=$!
guests=()
trap 'kill "$host" "${guests[@]}" 2>/dev/null || true' EXIT
sleep .3
for ((i=0; i<clients; i++)); do
 ./grenville "${common[@]}" --connect 127.0.0.1 --ca "$certs/cert.pem" &
 guests+=($!)
done
for pid in "${guests[@]}"; do wait "$pid"; done
wait "$host"
trap - EXIT
