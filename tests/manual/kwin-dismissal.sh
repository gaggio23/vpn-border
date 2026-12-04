#!/usr/bin/env bash
set -euo pipefail

binary=$(realpath "${1:-build/vpn-border}")
scratch=$(mktemp -d /tmp/vpn-border-kwin.XXXXXX)
printf 'Test logs in %s\n' "$scratch"
mkdir -p "$scratch"/{runtime,config,cache,data,state}
chmod 700 "$scratch/runtime"
export XDG_RUNTIME_DIR="$scratch/runtime" XDG_CONFIG_HOME="$scratch/config"
export XDG_CACHE_HOME="$scratch/cache" XDG_DATA_HOME="$scratch/data" XDG_STATE_HOME="$scratch/state"
export DBUS_SYSTEM_BUS_ADDRESS="unix:path=$scratch/unused-system-bus"
export QT_FORCE_STDERR_LOGGING=1 LIBGL_ALWAYS_SOFTWARE=1
unset WAYLAND_DISPLAY WAYLAND_SOCKET DISPLAY JOURNAL_STREAM INVOCATION_ID

# Omit session service activation directories so the test cannot launch host services.
cat > "$scratch/session.conf" <<BUS
<busconfig>
  <type>session</type>
  <listen>unix:tmpdir=$XDG_RUNTIME_DIR</listen>
  <policy context="default">
    <allow send_destination="*"/>
    <allow receive_sender="*"/>
    <allow own="*"/>
  </policy>
</busconfig>
BUS

# Run KWin and its scripting calls on a fresh session bus and a virtual output.
dbus-run-session --config-file="$scratch/session.conf" -- bash -euo pipefail -s -- "$binary" "$scratch" <<'SESSION'
binary=$1
scratch=$2
kwin_wayland --virtual --width 800 --height 600 --socket vpn-border-kwin \
    --no-lockscreen --no-global-shortcuts > "$scratch/kwin.log" 2>&1 &
kwin=$!
preview=''
cleanup() {
    if [[ -n "$preview" ]]; then
        kill -TERM "$preview" 2>/dev/null || true
        wait "$preview" || true
    fi
    kill -TERM "$kwin" 2>/dev/null || true
    wait "$kwin" || true
}
trap cleanup EXIT

export WAYLAND_DISPLAY=vpn-border-kwin
for i in {1..100}; do
    if [[ -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ]] &&
       busctl --user status org.kde.KWin >/dev/null 2>&1; then
        break
    fi
    kill -0 "$kwin"
    sleep 0.05
done
WAYLAND_DEBUG=client "$binary" --preview > "$scratch/wayland.log" 2>&1 &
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

if "$binary" --preview > "$scratch/duplicate.log" 2>&1; then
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
