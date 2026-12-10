#!/bin/sh
# make SHELL=tools/time-shell.sh TIMELOG=FILE (make profile): runs each
# recipe line as /bin/sh would and adds "seconds<TAB>command" to TIMELOG.
s=$(date +%s%N)
/bin/sh "$@"
rc=$?
e=$(date +%s%N)
[ -n "$TIMELOG" ] && printf '%s\t%s\n' "$(( (e - s) / 1000000 ))" \
  "$(printf '%s' "$2" | tr '\n' ' ')" >> "$TIMELOG"
exit $rc
