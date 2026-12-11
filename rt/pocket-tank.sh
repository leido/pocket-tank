#!/bin/sh
# pocket-tank on the Surface RT: the Tab5's glass (1280 x 720) over the whole screen, a finger on the glass.
# Run from the Wayland session, or over ssh with XDG_RUNTIME_DIR and WAYLAND_DISPLAY said.
# Q or Escape saves and leaves, and so does `systemctl --user stop pocket-tank`: on SIGTERM the tank saves first.
cd "$(dirname "$0")/../sim" || exit 1
exec ./fishsim --fullscreen "$@"
