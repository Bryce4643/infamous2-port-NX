#!/bin/sh
set -eu
: "${SWITCH_LSFG_SDK:?renderer training requires the LSFG SDK}"
exec python3 switch/pgo/build_renderer.py "$@"
