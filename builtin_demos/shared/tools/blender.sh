#!/usr/bin/env bash
# Runs a Blender script without a window, at the lowest priority: blender.sh <script.py> [arguments after --]
# The script can `import icelib`. Blender cannot see /tmp, so keep files under the home folder.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
script=$(realpath "$1"); shift
run=(blender); command -v blender >/dev/null || run=(flatpak run "--env=PYTHONPATH=$here" --env=CUDA_VISIBLE_DEVICES= org.blender.Blender)
# Renders and the denoiser stay on the processor: no graphics card is shown to Blender.
export PYTHONPATH=$here CUDA_VISIBLE_DEVICES=
nice -n 19 "${run[@]}" -b --factory-startup --python-use-system-env -P "$script" -- "$@" 2>&1 |
	grep -vE '^$|^Blender |^Fra:|INFO|^Saved:|^Time:' || true
