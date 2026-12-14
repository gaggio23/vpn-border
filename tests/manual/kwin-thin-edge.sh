#!/usr/bin/env bash
set -euo pipefail

source "$(dirname "$0")/kwin-common.sh"
run_kwin_test thin-edge 16s "${1:-build/vpn-border}" <<'SESSION'
binary=$1
scratch=$2
source "$3"
start_kwin vpn-border-virtual --width 3840 --height 2160 --output-count 2 --no-kactivities

# Put the integer-scale output to the left of the fractional-scale output.
# The center of its original one-pixel right edge is on KWin's output-selection boundary.
kscreen-doctor output.Virtual-1.scale.1 output.Virtual-1.position.0,0 \
    output.Virtual-0.scale.1.7 output.Virtual-0.position.3840,0 2>&1 | head -c "$limit" > "$scratch/layout.log"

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
