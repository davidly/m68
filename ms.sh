#!/bin/bash
set -e
script_dir="$(cd -- "$(dirname -- "$0")" && pwd)"
exec "$script_dir/tools/build-host.sh" sanitize m68 "$@"
