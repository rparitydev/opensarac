#!/bin/sh
# Window test of a Linux build in the container (Xvfb, openbox, PulseAudio null sink): first start without game data
# (setup message, no folder dialog), main menu, sound, typing "f" in the name field, Alt+Enter full screen and back,
# 1280x720, choosing the screen size in the graphics options, three clean exits. Pictures and logs go to /out.
#
#   docker build -t opensarac-linux -f tools/docker/linux-build.Dockerfile tools/docker
#   docker build -t opensarac-linux-x -f tools/docker/linux-window.Dockerfile tools/docker
#   docker run --rm -v "$PWD":/src:ro -v opensarac-linux-build:/build opensarac-linux-x \
#     sh -c 'cmake -S /src -B /build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo && cmake --build /build'
#   docker run --rm -v "$PWD":/src:ro -v opensarac-linux-build:/build -v <game dir>:/data:ro -v "$PWD/out/linux":/out \
#     opensarac-linux-x timeout 300 sh /src/tools/docker/linux-window-test.sh
# Afterwards remove the images, the volume, the base image and the build cache.
set -u
GAME=${GAME:-/build/opensarac}
export HOME=/tmp/home XDG_CONFIG_HOME=/tmp/home/.config XDG_RUNTIME_DIR=/tmp/run DISPLAY=:99
# under Xvfb SDL would see every XTEST mouse click twice (XInput2 and core events): core events only
export SDL_VIDEO_X11_XINPUT2=0
mkdir -p "$HOME" /tmp/run /out
chmod 700 /tmp/run
Xvfb :99 -screen 0 1600x1200x24 >/dev/null 2>&1 &
sleep 1
openbox >/dev/null 2>&1 &
pulseaudio -D --exit-idle-time=-1 >/dev/null 2>&1
sleep 2
pactl load-module module-null-sink sink_name=out >/dev/null && pactl set-default-sink out
fails=0
shot() { xwd -root -silent | convert xwd:- "/out/$1.png"; }
check() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: '$2' (expected '$3')"; fails=$((fails + 1)); fi; }
size() { xdotool getwindowgeometry "$1" | sed -n 's/.*Geometry: //p'; }
stop() { kill "$1" 2>/dev/null; sleep 2; kill -9 "$1" 2>/dev/null; wait "$1" 2>/dev/null; }
game() { xdotool search --name '^OpenSARAC' 2>/dev/null | head -1; }

# 1) without game data: the setup message; "Choose folder..." without portal / zenity names the other ways
"$GAME" > /out/setup.log 2>&1 &
P=$!
sleep 5
shot 01-setup
W=$(game)
check "setup message" "$(xdotool getwindowname "$W" 2>/dev/null)" "OpenSARAC - setup"
xdotool windowactivate "$W"
xdotool key Return  # the default button: "Choose folder..."
sleep 4
shot 02-no-dialog
check "no folder dialog reported" "$(grep -c '^folder dialog: File dialog' /out/setup.log)" "1"
stop $P

# 2) with game data: window, sound, name field, full screen
"$GAME" --data /data > /out/game.log 2>&1 &
P=$!
sleep 7
W=$(game)
xdotool windowactivate "$W"
check "window 1280x960" "$(size "$W")" "1280x960"
parec -d out.monitor --raw --format=s16le --channels=2 --rate=44100 > /tmp/sound.raw 2>/dev/null &
R=$!
sleep 4
kill $R
check "sound" "$(python3 -c "import sys; d=open('/tmp/sound.raw','rb').read(); print(int(any(d)))")" "1"
shot 03-menu
xdotool type --delay 100 ff
sleep 2
check "f types in the name field" "$(size "$W")" "1280x960"
xdotool key alt+Return
sleep 3
check "Alt+Enter full screen" "$(size "$W")" "1600x1200"
shot 04-full
xdotool key alt+Return
sleep 3
check "Alt+Enter back" "$(size "$W")" "1280x960"
stop $P

# 3) 1280x720
"$GAME" --data /data --res 1280x720 > /out/wide.log 2>&1 &
P=$!
sleep 7
check "--res 1280x720" "$(size "$(game)")" "1280x720"
shot 05-wide
stop $P

# 4) the screen size in the graphics options (A316): "Hauptspiel", "Optionen", "Grafik", the list "Bildschirmauflösung"
#    (three rows and a scroller; chosen with the keys): 1280X720, Ok; 1920X1080 on the 1600x1200 desktop (window scaled
#    down, 16:9 kept); back to 640X480
"$GAME" --data /data > /out/switch.log 2>&1 &
P=$!
sleep 7
W=$(game)
xdotool windowactivate "$W"
# a click at x, y of the 640x480 picture: 4:3 in the middle of the window, whatever its size
cu() {
  eval "$(xdotool getwindowgeometry --shell "$W")"
  set -- $(awk -v x="$1" -v y="$2" -v w="$WIDTH" -v h="$HEIGHT" 'BEGIN {
    uw = w * 3 >= h * 4 ? h * 4 / 3 : w; uh = uw * 3 / 4
    printf "%d %d", (w - uw) / 2 + x * uw / 640, (h - uh) / 2 + y * uh / 480 }')
  xdotool mousemove --window "$W" "$1" "$2"
  xdotool click 1
  sleep 1.5
}
keys() { xdotool key --delay 150 "$@"; sleep 1.5; }
cfgres() { sed -n 's/^Resolution = //p' "$XDG_CONFIG_HOME/opensarac/opensarac.cfg" 2>/dev/null; }
cu 320 215; cu 320 362; cu 320 310
cu 546 370; shot 06-list; keys Down Down Down Down Return
check "1280X720 chosen: window" "$(size "$W")" "1280x720"
cu 124 455
check "Ok stores Resolution" "$(cfgres)" "1280x720"
shot 07-options-wide
cu 320 310; cu 546 370; keys Down Down Return
check "1920X1080 on a smaller desktop: smaller window, 16:9" \
  "$(size "$W" | awk -Fx '{ print ($1 < 1920 && $1 * 9 >= $2 * 16 - 16 && $1 * 9 <= $2 * 16 + 16) }')" "1"
shot 08-1920
cu 546 370; keys Up Up Up Up Up Up Return; cu 124 455
check "640X480 removes Resolution" "$(cfgres)" ""
stop $P

# 5) Escape in the main menu quits cleanly (three times)
for i in 1 2 3; do
  "$GAME" --data /data > /out/quit.log 2>&1 &
  P=$!
  sleep 7
  xdotool key Escape
  sleep 5
  kill -9 $P 2>/dev/null
  wait $P
  check "quit $i" "$?" "0"
done
echo "window test: $fails failed"
[ $fails -eq 0 ]
