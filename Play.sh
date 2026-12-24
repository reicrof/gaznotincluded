#!/bin/sh
set -eu
cd "$(dirname "$0")"
if [ -x ./grenville ]; then exec ./grenville "$@"; fi
if [ ! -x ./build/grenville ]; then make -s; fi
cd build
exec ./grenville "$@"
