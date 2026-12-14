#!/usr/bin/env bash
set -euo pipefail

source "$(dirname "$0")/kwin-common.sh"
run_kwin_test dismissal 30s "${1:-build/vpn-border}" <<'SESSION'
binary=$1
scratch=$2
source "$3"
start_kwin vpn-border-kwin --width 800 --height 600

# The assertions poll this trace live, so write directly without a buffering pipe.
(
    ulimit -f "$((limit / 1024))"
    export WAYLAND_DEBUG=client
    exec "$binary" --preview
) > "$scratch/wayland.log" 2>&1 &
preview=$!
for i in {1..100}; do
    if grep -q 'set_anchor(11)' "$scratch/wayland.log" &&
       [[ $(grep -c '\.attach(wl_buffer' "$scratch/wayland.log") -eq 4 ]]; then
        break
    fi
    kill -0 "$preview"
    sleep 0.05
done
[[ $(grep -c '\.attach(wl_buffer' "$scratch/wayland.log") -eq 4 ]]

if "$binary" --preview 2>&1 | head -c "$limit" > "$scratch/duplicate.log"; then
    exit 1
else
    [[ $? -eq 78 ]]
    grep -q 'preview is already running' "$scratch/duplicate.log"
fi

cat > "$scratch/close-edge.js" <<'JS'
const edge = workspace.windowList().find(window =>
    String(window.resourceClass) === "vpn-border" && window.frameGeometry.height === 3 && window.frameGeometry.y === 0
);
if (!edge) {
    throw new Error("Could not find the preview's top edge");
}
edge.closeWindow();
JS
read -r _ script_id < <(busctl --user call org.kde.KWin /Scripting org.kde.kwin.Scripting \
    loadScript ss "$scratch/close-edge.js" vpn-border-test)
[[ "$script_id" =~ ^[0-9]+$ ]]
busctl --user call org.kde.KWin "/Scripting/Script$script_id" org.kde.kwin.Script run

for i in {1..100}; do
    if [[ $(grep -c '\.attach(wl_buffer' "$scratch/wayland.log") -eq 5 ]]; then
        break
    fi
    kill -0 "$preview"
    sleep 0.05
done
[[ $(grep -c 'zwlr_layer_surface_v1#.*\.closed()' "$scratch/wayland.log") -eq 1 ]]
[[ $(grep -c 'get_layer_surface(' "$scratch/wayland.log") -eq 5 ]]
[[ $(grep -c 'set_anchor(13)' "$scratch/wayland.log") -eq 2 ]]
[[ $(grep -c '\.attach(wl_buffer' "$scratch/wayland.log") -eq 5 ]]
kill -TERM "$preview"
wait "$preview"
preview=''
printf 'Verified preview independence, duplicate preview rejection and one replacement after KWin dismissal.\n'
SESSION
