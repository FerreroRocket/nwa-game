#!/bin/sh
# Check a linked app against the project's RAM and flash budgets.
# usage: check-budget.sh app.elf app.bin RAM_BUDGET_KB FLASH_BUDGET_KB
# RAM  = .data + .bss (static; the heap is whatever remains in the window),
#        measured as the span from the RAM origin to _heap_start, so padding
#        and any section the script doesn't name are counted too
# Flash = size of the flat binary rounded up to 64 KiB external-app sectors
set -eu

ELF=$1
BIN=$2
RAM_KB=$3
FLASH_KB=$4
SIZE=${SIZE:-arm-none-eabi-size}
NM=${NM:-arm-none-eabi-nm}

section() {
  "$SIZE" -A "$ELF" | awk -v s="$1" '$1 == s { print $2; found = 1 } END { if (!found) print 0 }'
}

sym() {
  v=$("$NM" "$ELF" | awk -v s="$1" '$3 == s { print $1 }')
  [ -n "$v" ] || { echo "error: no symbol $1 in $ELF" >&2; exit 1; }
  printf '%d' "0x$v"
}

DATA=$(section .data)
BSS=$(section .bss)
RAM=$(( $(sym _heap_start) - $(sym _data_section_start_ram) ))
BIN_BYTES=$(wc -c < "$BIN" | tr -d ' ')
SECTOR=65536
FLASH=$(( (BIN_BYTES + SECTOR - 1) / SECTOR * SECTOR ))

printf 'SIZE    RAM   %7d B static (.data %d + .bss %d)  budget %d KiB\n' \
  "$RAM" "$DATA" "$BSS" "$RAM_KB"
printf 'SIZE    FLASH %7d B (%d B binary, 64 KiB sectors)  budget %d KiB\n' \
  "$FLASH" "$BIN_BYTES" "$FLASH_KB"

FAIL=0
if [ "$RAM" -gt $((RAM_KB * 1024)) ]; then
  echo "error: static RAM over budget" >&2
  FAIL=1
fi
if [ "$FLASH" -gt $((FLASH_KB * 1024)) ]; then
  echo "error: flash over budget" >&2
  FAIL=1
fi
exit $FAIL
