#!/bin/sh
# Builds the Brick (ARM64) version inside Docker, the same way as Stillpoint.
set -e
cd "$(dirname "$0")"
docker run --rm --platform linux/arm64 -v "$PWD":/src -w /src debian:bookworm \
  sh -c "apt-get update -qq && apt-get install -y -qq gcc make libsdl2-dev >/dev/null && make clean port"
echo
echo "Done: dist/ports"
