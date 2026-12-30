#!/usr/bin/env bash
# Fetches what a browser build needs besides `just setup`: the pinned Emscripten, the SDL commit
# with a WebGPU backend, and Rust's WebAssembly target. With --chrome also a Chrome to test with.
#
#   scripts/toolchain/browser-setup.sh [--chrome]
#
# About 1.8 GB in .cache/vendor. Running it again fetches only what is missing.

set -euo pipefail

emsdk_commit=8a318c8b9a41a21936328f0fdff3498d46b7b518
emscripten=7.0.5
chrome=159.0.8154.112
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
vendor="$root/.cache/vendor"

emsdk="${EMSDK:-$vendor/emsdk}"
if [ ! -d "$emsdk/.git" ]; then
	mkdir -p "$(dirname "$emsdk")"
	git clone --quiet https://github.com/emscripten-core/emsdk "$emsdk"
	git -C "$emsdk" checkout --quiet "$emsdk_commit"
fi
if ! grep -qs "\"$emscripten\"" "$emsdk/upstream/emscripten/emscripten-version.txt"; then
	"$emsdk/emsdk" install "$emscripten"
	"$emsdk/emsdk" activate "$emscripten"
fi

# The commit joins the submodule's objects. Its checkout stays at the desktop pin.
commit=$(sed -n 's/^set(MONO_SDL_BROWSER_COMMIT \([0-9a-f]*\)).*/\1/p' "$root/mono.build/MonoSdlBrowser.cmake")
if ! git -C "$root/mono.vendor/sdl" cat-file -e "$commit^{commit}" 2>/dev/null; then
	git -C "$root/mono.vendor/sdl" fetch --quiet --depth 1 origin "$commit"
fi

rustup target add wasm32-unknown-unknown

if [ "${1:-}" = --chrome ] && [ ! -x "$vendor/chrome/chrome-linux64/chrome" ]; then
	mkdir -p "$vendor/chrome"
	curl -fL --retry 3 -o "$vendor/chrome/chrome.zip" \
		"https://storage.googleapis.com/chrome-for-testing-public/$chrome/linux64/chrome-linux64.zip"
	cmake -E chdir "$vendor/chrome" cmake -E tar xf chrome.zip
	rm "$vendor/chrome/chrome.zip"
fi
echo "ready for just browser"
