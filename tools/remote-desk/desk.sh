#!/usr/bin/env bash
# desk.sh HOST COMMAND...  - drive the X11 desktop of HOST (user@host, key login)
#   desk.sh max@192.168.0.184 shot 1 > screen.png
#   desk.sh max@192.168.0.184 click 674 420 -- wait 2 -- shot 1 > screen.png
#   desk.sh max@192.168.0.184 install      copies desk.py, boardreset.py, serialtcp.py to ~/
#   desk.sh max@192.168.0.184 reset        resets the board on /dev/ttyUSB0 (port must be free)
set -e
host=$1; shift
here=$(cd "$(dirname "$0")" && pwd)
ssh_opts=(-o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o ConnectTimeout=10 -o LogLevel=ERROR)
case "$1" in
  install) scp -q "${ssh_opts[@]}" "$here/desk.py" "$here/boardreset.py" "$here/serialtcp.py" "$host:" && echo installed ;;
  reset)   ssh "${ssh_opts[@]}" "$host" "python3 ~/boardreset.py ${2:-/dev/ttyUSB0}" ;;
  *)       q=$(printf '%q ' "$@"); ssh "${ssh_opts[@]}" "$host" "python3 ~/desk.py $q" ;;
esac
