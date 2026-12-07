#!/bin/sh
set -eu
exec python relay.py --config "${RELAY_CONFIG:-/etc/chytra-budka/relay.toml}"
