#!/usr/bin/env bash
# Sourced by the test driver and by its private D-Bus session.
limit=262144

run_kwin_test() {
    local name=$1 deadline=$2 binary scratch status log
    binary=$(realpath "$3")
    scratch=$(mktemp -d "${KWIN_TEST_LOG_DIR:-/tmp}/vpn-border-$name.XXXXXX")
    printf 'Test logs in %s\n' "$scratch"
    mkdir -m 700 "$scratch"/{runtime,config,cache,data,state}
    export XDG_RUNTIME_DIR="$scratch/runtime" XDG_CONFIG_HOME="$scratch/config"
    export XDG_CACHE_HOME="$scratch/cache" XDG_DATA_HOME="$scratch/data" XDG_STATE_HOME="$scratch/state"
    export DBUS_SYSTEM_BUS_ADDRESS="unix:path=$scratch/unused-system-bus"
    export QT_FORCE_STDERR_LOGGING=1 LIBGL_ALWAYS_SOFTWARE=1
    unset WAYLAND_DISPLAY WAYLAND_SOCKET DISPLAY JOURNAL_STREAM INVOCATION_ID
    ulimit -c 0

    # Omit session service activation directories so the test cannot launch host services.
    cat > "$scratch/session.conf" <<BUS
<busconfig>
  <type>session</type><listen>unix:tmpdir=$XDG_RUNTIME_DIR</listen>
  <policy context="default"><allow send_destination="*"/><allow receive_sender="*"/><allow own="*"/></policy>
</busconfig>
BUS

    {
        if command -v pacman >/dev/null; then
            pacman -Q kwin qt6-base qt6-declarative layer-shell-qt mesa libkscreen wayland dbus systemd || true
        fi
        printf 'uid=%s HOME=%s runtime=%s LIBGL_ALWAYS_SOFTWARE=%s\n' \
            "$UID" "$HOME" "$XDG_RUNTIME_DIR" "$LIBGL_ALWAYS_SOFTWARE"
        command -v kwin_wayland || true
        grep -E '^(CapBnd|NoNewPrivs|Seccomp):' /proc/self/status || true
        ls -ld "$XDG_RUNTIME_DIR" /dev/dri /dev/shm || true
        df -h /dev/shm || true
    } > "$scratch/environment.log" 2>&1
    cat "$scratch/environment.log"

    if timeout --kill-after=1s "$deadline" dbus-run-session --config-file="$scratch/session.conf" -- \
        bash -euo pipefail -s -- "$binary" "$scratch" "${BASH_SOURCE[0]}"; then
        return 0
    else
        status=$?
    fi
    printf '%s failed (status %d). Bounded log tails follow.\n' "$name" "$status" >&2
    for log in "$scratch"/*.log; do
        [[ -s "$log" && $log != */environment.log ]] || continue
        printf '\n--- %s ---\n' "${log##*/}" >&2
        tail -c 16384 "$log" >&2 || true
    done
    return "$status"
}

start_kwin() {
    local display=$1 status=0 i
    shift
    # Keep draining after the cap so logging cannot kill the compositor with SIGPIPE.
    kwin_wayland --virtual --socket "$display" --no-lockscreen --no-global-shortcuts "$@" \
        > >(head -c "$limit" > "$scratch/kwin.log"; cat >/dev/null) 2>&1 &
    kwin=$!
    trap cleanup EXIT
    export WAYLAND_DISPLAY="$display"
    for i in {1..100}; do
        if ! kill -0 "$kwin" 2>/dev/null; then
            wait "$kwin" || status=$?
            kwin=''
            printf 'KWin exited before readiness (status %d).\n' "$status" >&2
            # Even a successful early exit fails the test.
            return "$((status == 0 ? 1 : status))"
        fi
        if [[ -S "$XDG_RUNTIME_DIR/$display" ]] &&
           busctl --user status org.kde.KWin >/dev/null 2>&1; then
            return 0
        fi
        sleep 0.05
    done
    printf 'KWin readiness timed out waiting for %s and org.kde.KWin.\n' "$display" >&2
    return 1
}

cleanup() {
    if [[ -n ${preview:-} ]]; then
        kill -TERM "$preview" 2>/dev/null || true
        wait "$preview" || true
    fi
    if [[ -n "$kwin" ]]; then
        kill -TERM "$kwin" 2>/dev/null || true
        wait "$kwin" || true
    fi
}
