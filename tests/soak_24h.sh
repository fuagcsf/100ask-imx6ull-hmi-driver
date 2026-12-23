#!/bin/sh
# HMI 24h aging test (S-01) - run on the board as root
# Usage: sh soak_24h.sh [duration_seconds] [interval_seconds]
# Default: 86400 s (24 h), sample every 60 s.
# Log: /root/hmi_soak.log (falls back to /tmp/hmi_soak.log if /root is read-only)

DURATION=${1:-86400}
INTERVAL=${2:-60}
LOG=${LOG:-/root/hmi_soak.log}
ERR_RE='Oops|BUG:|Kernel panic|Call Trace|soft lockup|hard LOCKUP'

if ! mkdir -p "$(dirname "$LOG")" 2>/dev/null || ! touch "$LOG" 2>/dev/null; then
	LOG=/tmp/hmi_soak.log
	touch "$LOG"
fi

irq_count() {
	awk '/gt9xx|goodix/ { s=0; for (i=2;i<=NF;i++) if ($i ~ /^[0-9]+$/) s+=$i; print s+0; exit }' /proc/interrupts
}

START_EPOCH=$(date +%s)
START_UP=$(awk '{print int($1)}' /proc/uptime)
ERR0=$(dmesg 2>/dev/null | grep -cE "$ERR_RE")

{
	echo "=== HMI 24h soak start: $(date '+%Y-%m-%d %H:%M:%S') ==="
	echo "log=$LOG duration=${DURATION}s interval=${INTERVAL}s start_epoch=$START_EPOCH"
	echo "kernel: $(uname -a)"
	echo "input_devices:"
	grep -E '^(N: Name|H: Handlers)' /proc/bus/input/devices 2>/dev/null
	echo "gt9xx_irq_line: $(grep -i gt9xx /proc/interrupts | tr -s ' ')"
	echo "oops_at_start=$ERR0"
} >> "$LOG" 2>&1

while :; do
	NOW=$(date +%s)
	ELAPSED=$((NOW - START_EPOCH))
	[ "$ELAPSED" -ge "$DURATION" ] && break
	UP=$(awk '{print int($1)}' /proc/uptime)
	IRQ=$(irq_count)
	MEM=$(awk '/^MemFree:/{print $2}' /proc/meminfo)
	OOPS=$(dmesg 2>/dev/null | grep -cE "$ERR_RE")
	echo "$(date '+%F %T') elapsed=${ELAPSED}s uptime=${UP}s gt9xx_irq=${IRQ} memfree_kB=${MEM} oops=${OOPS} load=$(cut -d' ' -f1-3 /proc/loadavg)"
	sleep "$INTERVAL"
done >> "$LOG" 2>&1

END_EPOCH=$(date +%s)
END_UP=$(awk '{print int($1)}' /proc/uptime)
ERRS=$(dmesg 2>/dev/null | grep -cE "$ERR_RE")

{
	echo "=== HMI 24h soak end: $(date '+%Y-%m-%d %H:%M:%S') ==="
	echo "elapsed=$((END_EPOCH - START_EPOCH))s uptime=${END_UP}s (start_uptime=${START_UP}s)"
	echo "gt9xx_irq=$(irq_count)"
	echo "oops_at_end=$ERRS (at_start=$ERR0)"
	echo "--- matched dmesg lines (tail -50) ---"
	dmesg 2>/dev/null | grep -iE "$ERR_RE" | tail -50
	echo "=== DONE ==="
} >> "$LOG" 2>&1

echo "SOAK_DONE log=$LOG elapsed=$((END_EPOCH - START_EPOCH))s oops=$ERRS"
