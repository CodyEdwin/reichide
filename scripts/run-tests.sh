#!/bin/sh
# Convenience wrapper: build and run every C + Java test through make.
set -e
cd "$(dirname "$0")/.."
exec make test
