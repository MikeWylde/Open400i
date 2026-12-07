#!/bin/sh
# Builds `make release` twice, from two copies of the source tree placed in
# directories with different names, and checks that the two archives are
# byte-for-byte identical. Used by `make check-reproducible`.
set -eu
top=$(pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/open400i-repro.XXXXXX")
trap 'rm -rf "$work"' EXIT
for name in first-copy second-tree; do
    mkdir "$work/$name"
    # The source only: no build output, no version-control or tool folders.
    tar -C "$top" --exclude=./build --exclude='./.?*' -cf - . | tar -C "$work/$name" -xf -
    make -s -C "$work/$name" release > "$work/$name.out" 2>&1 || {
        cat "$work/$name.out"
        echo "make release failed in $name"
        exit 1
    }
done
version=$(cat VERSION)
a="$work/first-copy/build/open400i-$version.tar.gz"
b="$work/second-tree/build/open400i-$version.tar.gz"
if cmp -s "$a" "$b"; then
    echo "Reproducible: open400i-$version.tar.gz $(sha256sum "$a" | cut -d' ' -f1)"
else
    echo "Release archives differ:"
    diff "$work/first-copy/build/release/open400i-$version/SHA256SUMS" \
         "$work/second-tree/build/release/open400i-$version/SHA256SUMS" || true
    exit 1
fi
