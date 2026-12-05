#!/bin/bash
# Container step: build the hardware probe (switch2/probe) -> switch2/probe/inf2probe.nro.
set -eu
L="$(bash /src/switch2/scripts/libounce_hz.sh)"
make -C /src/switch2/probe HZ2_LIB="$L" "$@"
