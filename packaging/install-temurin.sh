#!/bin/sh
# Install pinned Eclipse Temurin JDKs used by ReichIDE (JDK 21 for Gradle and
# JDK 25 for jdtls) into /opt/temurin/jdk-{21,25}. Verifies SHA-256.
set -eu
BASE=${1:-/opt/temurin}
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
# Reproducible, pinned Temurin 21/25 tarballs (update URLs and SHA-256
# together when bumping the JDKs).
install_one() {
  major=$1; url=$2; sha=$3; name=$4
  curl -fsSL -o "$TMP/$name" "$url"
  echo "$sha  $TMP/$name" | sha256sum -c -
  mkdir -p "$TMP/extract-$major"
  tar -xzf "$TMP/$name" -C "$TMP/extract-$major"
  top=$(ls -d "$TMP/extract-$major"/*)
  mkdir -p "$BASE"
  rm -rf "$BASE/jdk-$major"
  cp -a "$top" "$BASE/jdk-$major"
}
install_one 21 \
  'https://github.com/adoptium/temurin21-binaries/releases/download/jdk-21.0.13.1%2B2/OpenJDK21U-jdk_aarch64_linux_hotspot_21.0.13.1_2.tar.gz' \
  8c72816a6b308842d5ed1f13e5826b69c567da4784f7238d7e800efa71fe54b1 \
  OpenJDK21U-jdk_aarch64_linux_hotspot_21.0.13.1_2.tar.gz
install_one 25 \
  'https://github.com/adoptium/temurin25-binaries/releases/download/jdk-25.0.5.1%2B2/OpenJDK25U-jdk_aarch64_linux_hotspot_25.0.5.1_2.tar.gz' \
  c37879e0d08eeb1baa69fcbb7758cd455b7b1c0ceab1e2a136ccb1713c530984 \
  OpenJDK25U-jdk_aarch64_linux_hotspot_25.0.5.1_2.tar.gz
echo "installed Temurin JDK 21 and 25 under $BASE"
