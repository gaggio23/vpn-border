#!/usr/bin/env bash
set -euo pipefail

binary=$(realpath "${1:-build/vpn-border}")
scratch=$(mktemp -d /tmp/vpn-border-thin-edge.XXXXXX)
printf 'Test logs in %s\n' "$scratch"
mkdir -m 700 "$scratch"/{runtime,config,cache,data,state}
export XDG_RUNTIME_DIR="$scratch/runtime" XDG_CONFIG_HOME="$scratch/config"
export XDG_CACHE_HOME="$scratch/cache" XDG_DATA_HOME="$scratch/data" XDG_STATE_HOME="$scratch/state"
export DBUS_SYSTEM_BUS_ADDRESS="unix:path=$scratch/unused-system-bus"
export QT_FORCE_STDERR_LOGGING=1 LIBGL_ALWAYS_SOFTWARE=1
unset WAYLAND_DISPLAY WAYLAND_SOCKET DISPLAY JOURNAL_STREAM INVOCATION_ID
ulimit -c 0

cat > "$scratch/session.conf" <<BUS
<busconfig>
  <type>session</type><listen>unix:tmpdir=$XDG_RUNTIME_DIR</listen>
  <policy context="default"><allow send_destination="*"/><allow receive_sender="*"/><allow own="*"/></policy>
</busconfig>
BUS

exec timeout --kill-after=1s 16s dbus-run-session --config-file="$scratch/session.conf" -- \
    bash -euo pipefail -s -- "$binary" "$scratch" <<'SESSION'
binary=$1
scratch=$2
limit=262144
kwin_wayland --virtual --width 3840 --height 2160 --output-count 2 --socket vpn-border-virtual \
    --no-lockscreen --no-global-shortcuts --no-kactivities > >(head -c "$limit" > "$scratch/kwin.log") 2>&1 &
kwin=$!
cleanup() {
    kill -TERM "$kwin" 2>/dev/null || true
    wait "$kwin" || true
}
trap cleanup EXIT

export WAYLAND_DISPLAY=vpn-border-virtual
for i in {1..100}; do
    if [[ -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ]] &&
       busctl --user status org.kde.KWin >/dev/null 2>&1; then
        break
    fi
    kill -0 "$kwin"
    sleep 0.05
done
# Put the integer-scale output to the left of the fractional-scale output.
# The center of its original one-pixel right edge is on KWin's output-selection boundary.
kscreen-doctor output.Virtual-1.scale.1 output.Virtual-1.position.0,0 \
    output.Virtual-0.scale.1.7 output.Virtual-0.position.3840,0 > "$scratch/layout.log" 2>&1

for thickness in 1 2 3; do
    trace="$scratch/$thickness.log"
    config="$scratch/$thickness.ini"
    printf '[border]\nthickness=%s\n' "$thickness" > "$config"
    quit=INT
    if [[ $thickness -eq 2 ]]; then quit=TERM; fi
    if ! WAYLAND_DEBUG=client timeout --foreground --preserve-status --signal="$quit" --kill-after=.25s 1.3s \
        "$binary" --preview --config "$config" 2>&1 | head -c "$limit" > "$trace"; then
        printf 'Preview with thickness %s did not exit cleanly. See %s\n' "$thickness" "$trace" >&2
        exit 1
    fi
    count() { grep -Ec "$1" "$trace" || true; }
    extent=$thickness
    if [[ $extent -eq 1 ]]; then extent=2; fi
    buffers=$(count '\.create_buffer\(')
    [[ $(wc -c < "$trace") -lt $limit ]]
    [[ $(count 'get_layer_surface\(') -eq 8 && $(count 'zwlr_layer_surface_v1#[0-9]+\.destroy\(') -eq 8 ]]
    [[ $(count "set_size\\(0, $extent\\)") -eq 4 && $(count "set_size\\($extent, 0\\)") -eq 4 ]]
    [[ $(count "set_margin\\($thickness, 0, $thickness, 0\\)") -eq 4 ]]
    for width in 3840 2259; do
        [[ $(count "configure\\([0-9]+, $width, $extent\\)") -ge 2 ]]
    done
    for height in 2160 1271; do
        length=$((height - 2 * thickness))
        [[ $(count "configure\\([0-9]+, $extent, $length\\)") -ge 2 ]]
    done
    [[ $(count '\.preferred_scale\(204\)') -ge 4 ]]
    [[ $(count '\.configure\(') -le 16 && $(count '\.preferred_scale\(') -le 28 ]]
    [[ $buffers -ge 8 && $buffers -le 24 && $(count 'wl_buffer#[0-9]+\.destroy\(') -eq $buffers ]]
    [[ $(count '\.attach\(wl_buffer') -ge 8 && $(count '\.attach\(wl_buffer') -le 24 ]]
    [[ $(count 'wl_surface#[0-9]+\.commit\(') -le 48 ]]
    [[ $(count 'set_input_region\(wl_region#') -eq 8 && $(count 'wl_region#[0-9]+\.add\(') -eq 0 ]]
    [[ $(count 'set_keyboard_interactivity\(0\)') -eq 8 ]]
    grep -q 'vpn-border stopped.' "$trace"
    printf 'Thickness %s: bounded configure/scale/commit traffic, %s buffers released, clean SIG%s.\n' \
        "$thickness" "$buffers" "$quit"
done
SESSION
