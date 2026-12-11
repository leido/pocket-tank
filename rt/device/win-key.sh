#!/bin/sh
# Win 键：鱼缸在跑就存档退出回桌面，没跑就打开
export XDG_RUNTIME_DIR=/run/user/10000
if systemctl --user is-active pocket-tank >/dev/null 2>&1; then
	exec systemctl --user stop pocket-tank
fi
exec systemctl --user start pocket-tank
