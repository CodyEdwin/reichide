#!/bin/sh
# Download and install Eclipse JDT Language Server (pinned, checksum-verified).
# Usage: packaging/install-jdtls.sh [PREFIX] (default /opt/jdtls)
# Requires curl, sha256sum and write permission to PREFIX.
set -eu
PREFIX=${1:-/opt/jdtls}
VERSION=1.64.0
FILE=jdt-language-server-1.64.0-202612071418.tar.gz
SHA=3621cbc4649c676873676bfde8bcf07bf3ed08da19e04bd98ab8aff5debdf6fd
URL=https://download.eclipse.org/jdtls/milestones/${VERSION}/${FILE}
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
echo "downloading jdtls ${VERSION}..."
curl -sSL -o "$TMP/$FILE" "$URL"
echo "${SHA}  $TMP/$FILE" | sha256sum -c -
mkdir -p "$TMP/out"
tar -xzf "$TMP/$FILE" -C "$TMP/out"
mkdir -p "$PREFIX"
cp -a "$TMP/out/." "$PREFIX/"
echo "installed jdtls to $PREFIX"
