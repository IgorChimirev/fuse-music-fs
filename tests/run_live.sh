#!/bin/sh
# Isolated PulseAudio server: does not change the user's running audio session.
set -eu
music_test_dir=$(mktemp -d /tmp/musicfs-pulse.XXXXXX)
pulse_pid=
cleanup() {
    if [ -n "$pulse_pid" ]; then
        kill "$pulse_pid" 2>/dev/null || true
        wait "$pulse_pid" 2>/dev/null || true
    fi
    rm -rf -- "$music_test_dir"
}
trap cleanup EXIT HUP INT TERM
export PULSE_SERVER="unix:$music_test_dir/native"
export PULSE_RUNTIME_PATH="$music_test_dir/runtime"
mkdir "$PULSE_RUNTIME_PATH"
pulseaudio -n --daemonize=no --use-pid-file=no --exit-idle-time=-1 \
    --log-target="file:$music_test_dir/pulse.log" \
    --load="module-native-protocol-unix socket=$music_test_dir/native auth-anonymous=1" \
    --load="module-null-sink sink_name=musicfs rate=44100 channels=2" &
pulse_pid=$!
export MUSIC_TEST_PULSE_PID="$pulse_pid"
music_attempt=0
while [ ! -S "$music_test_dir/native" ]; do
    music_attempt=$((music_attempt+1))
    if [ "$music_attempt" -gt 100 ] || ! kill -0 "$pulse_pid" 2>/dev/null; then
        cat "$music_test_dir/pulse.log"
        exit 1
    fi
    sleep 0.05
done
"$@"
