#!/bin/sh
# Regenerates docs/cover.png: a throwaway HexChat (its own config folder, so
# your real one is untouched) joins a scripted channel on a local fake IRC
# server, and jhover-debug.so renders the window with the popup open.
#
#   make jhover-debug.so && tools/cover/make_cover.sh [OUT.png]
#
# Needs the dictionary (make dict). Briefly opens a HexChat window.
# The look comes from colors.conf (chat palette) and gtkrc (window chrome)
# next to this script; COVER_COLORS / COVER_GTKRC point elsewhere.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
out=$(realpath -m "${1:-$root/docs/cover.png}")
dict=${DICT_DIR:-$HOME/.config/hexchat/jhover}
port=${COVER_PORT:-16667}

cfg=$(mktemp -d)
trap 'kill "$ircd" 2>/dev/null; rm -rf "${cfg:?}"' EXIT

mkdir -p "$cfg/addons" "$(dirname "$out")"
cp "$root/jhover-debug.so" "$cfg/addons/"
cp "$here/cover.lua" "$cfg/addons/"
ln -s "$dict" "$cfg/jhover"
cp "${COVER_COLORS:-$here/colors.conf}" "$cfg/colors.conf"
grey=$(printf '\00314')   # mIRC colour 14 (grey) for timestamps
cat > "$cfg/hexchat.conf" <<EOF
gui_slist_skip = 1
gui_win_state = 0
gui_win_save = 1
gui_win_width = ${COVER_WIDTH:-1280}
gui_win_height = ${COVER_HEIGHT:-680}
gui_tab_pos = 6
gui_ulist_pos = 3
irc_nick1 = you
irc_user_name = you
irc_real_name = you
text_color_nicks = 1
gui_input_style = 0
gui_ulist_style = 0
stamp_text_format = ${grey}%H:%M
text_font = ${COVER_FONT:-Noto Sans Mono CJK JP 12}
EOF

python3 -I "$here/fake_ircd.py" "$port" &
ircd=$!
sleep 0.5
GTK2_RC_FILES=${COVER_GTKRC:-$here/gtkrc} COVER_PORT=$port COVER_OUT=$out timeout 20 hexchat -a -d "$cfg" >/dev/null 2>"$cfg/stderr.log" || true
grep '^jhover: cover' "$cfg/stderr.log" || { cat "$cfg/stderr.log"; exit 1; }
