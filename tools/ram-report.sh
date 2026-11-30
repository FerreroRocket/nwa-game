#!/bin/sh
# Print the app's RAM layout from the real link (nwlink's .elf) and the
# biggest RAM users from the linker map of the .nwa.
# usage: ram-report.sh app.elf app.map [N]
#
# With -fdata-sections every static variable is its own input section,
# .bss.NAME / .data.NAME, so the map gives a per-variable size. Names are
# static variable names (LTO hides which file they came from; grep for them).
set -eu

ELF=$1
MAP=$2
TOP=${3:-15}
NM=${NM:-arm-none-eabi-nm}

sym() { "$NM" "$ELF" | awk -v s="$1" '$3 == s { print $1 }'; }
hex() { printf '%d' "0x$1"; }

RAM0=$(hex "$(sym _data_section_start_ram)")
BSS1=$(hex "$(sym _bss_section_end_ram)")
HEAP0=$(hex "$(sym _heap_start)")
HEAP1=$(hex "$(sym _heap_end)")

echo "RAM layout (nwlink's linker script; RAM = one window: .data, .bss, heap)"
printf '  .data + .bss  %7d B  (%.1f KiB) static, from the RAM origin\n' \
  $((HEAP0 - RAM0)) "$(echo "$HEAP0 $RAM0" | awk '{ print ($1 - $2) / 1024 }')"
printf '  .bss          %7d B\n' $((BSS1 - RAM0))
printf '  heap          the rest of the window (sized at install; nothing in\n'
printf '                this build calls malloc: %s)\n' \
  "$(grep -qE '\b(_sbrk|malloc)\b' "$MAP" && echo 'WRONG, it does' || echo 'checked in the map')"
printf '  stack         none reserved: the app runs on Epsilon'"'"'s 32 KiB userland stack\n'
echo
echo "Biggest RAM users (linker map, input sections):"
# An input section line is " .bss.NAME 0xADDR 0xSIZE FILE"; a long NAME
# pushes address and size onto the next line.
awk '
  function hex(s,   i, n) {  # portable: mawk has no strtonum
    n = 0; s = tolower(s); sub(/^0x/, "", s)
    for (i = 1; i <= length(s); i++)
      n = n * 16 + index("0123456789abcdef", substr(s, i, 1)) - 1
    return n
  }
  /^ \.(bss|data)\./ {
    name = $1
    if (NF < 3) { getline; addr = $1; size = $2 } else { addr = $2; size = $3 }
    n = hex(size)
    if (n > 0) { sub(/^\./, "", name); printf "%d %s\n", n, name }
  }' "$MAP" | sort -rn | head -n "$TOP" | \
  awk '{ printf "  %7d B  %s\n", $1, $2 }'
