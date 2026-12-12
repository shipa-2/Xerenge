#!/bin/sh
# Fetches and builds the recompiler and system layer.
#
# The SDK is a separate checkout rather than vendored, and it is our fork: it
# carries fixes this title needs, including the vector pack defect that made the
# whole frontend draw blue. Upstream stays a remote, so the changes remain
# rebasable onto it.
set -e
root=$(cd "$(dirname "$0")/.." && pwd)
. "$root/scripts/platform.sh"
sdk="$root/rexglue-sdk"
# HTTPS, so that no SSH key is needed to fetch it.
fork=${XERENGE_SDK_REMOTE:-https://github.com/shipa-2/rexglue-xerenge.git}
sdk_revision=b31153b94d1b5e37b8be42a17d6a4554fe49a452
shortcuts="$root/patches/rexglue-gameplay-shortcuts.patch"

if [ ! -e "$sdk/.git" ]; then
    echo "== fetching the SDK into $sdk"
    git clone "$fork" "$sdk"
    git -C "$sdk" remote add upstream https://github.com/rexglue/rexglue-sdk 2>/dev/null || true
fi
if ! git -C "$sdk" cat-file -e "$sdk_revision^{commit}" 2>/dev/null; then
    retry git -C "$sdk" fetch "$fork" "$sdk_revision"
fi
if [ "$(git -C "$sdk" rev-parse HEAD)" != "$sdk_revision" ]; then
    git -C "$sdk" switch --detach "$sdk_revision"
fi

# An existing checkout may already have the patch from an earlier build.
if git -C "$sdk" apply --check "$shortcuts" 2>/dev/null; then
    git -C "$sdk" apply "$shortcuts"
elif ! git -C "$sdk" apply --reverse --check "$shortcuts"; then
    echo "Cannot apply gameplay shortcuts to $sdk. Check local edits or use a fresh checkout." >&2
    exit 1
fi

echo "== submodules"
git -C "$sdk" submodule sync --recursive
retry git -C "$sdk" submodule update --init --recursive --depth 1

echo "== building the SDK"
cmake --preset $XR_PRESET -S "$sdk"
cmake --build "$sdk/out/build/$XR_PRESET" --config Release --target rexglue -j"$XR_JOBS"

echo
echo "done. Code generator: $sdk/out/$XR_PRESET/rexglue$XR_EXE"
echo "Runtime libraries:  $sdk/out/$XR_PRESET"
