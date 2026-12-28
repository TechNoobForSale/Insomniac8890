#!/system/bin/sh
# Test tool for the Insomniac S7 test kernel (Exynos 8890). Needs root.
#   s7oc.sh                 shows speeds, voltages and heat, changes nothing
#   s7oc.sh try 1820        sets the RAM to one speed, checks it, back to stock
#   s7oc.sh try 1820 850    the same with your own voltage in mV
#   s7oc.sh keep 1820 [mV]  sets it, checks it and leaves it on until the restart
#   s7oc.sh compare         1539, 1716 and 1872 MHz against stock, about a minute
#   s7oc.sh compare 1820    the same for your own list. Only after a clean try.
#   s7oc.sh compare 1872:860    with your own voltage in mV
#                           1539 and 1716 are Samsung's own slower speeds
#   s7oc.sh stock           RAM back to stock
# A speed that is too fast freezes the phone: hold Volume Down + Power about
# 10 seconds. It starts at stock again. The log file names the last try.
R=$S7_ROOT
D=${LAB_DIR:-/data/local/tmp}
K=$R/sys/kernel/insomniac
LOG=$D/s7oc.txt
SEC=${SEC:-20}

[ "$(id -u)" = 0 ] || [ -n "$R" ] || { echo "This needs root (su)."; exit 1; }
[ -e $K/ram ] || { echo "This is not the test kernel: $K/ram is missing."; exit 1; }

say() { echo "$@"; echo "$@" >> $LOG; sync; }

show() {
	say "== $(cat $K/version), $(date '+%d %b %H:%M:%S'), up $(cut -d. -f1 $R/proc/uptime) s"
	say "$(cat $K/ram)"
	say "$(cat $K/heat)"
	say "heat limit: $(cat $K/heat_limit) C"
	say "AutoSMP (switches cores off by load): $(cat $R/sys/module/autosmp/parameters/enabled 2>/dev/null || echo none)"
	P=$(find_gpu)
	if [ -n "$P" ]; then
		say "GPU max: $(cat $P/max_clock 2>/dev/null) MHz, limits by heat and others: $(cat $P/dvfs_max_lock_status 2>/dev/null)"
		say "GPU steps and voltages:"
		say "$(cat $P/volt_table 2>/dev/null)"
	fi
	for c in 0 4; do
		say "CPU $c max: $(cat $R/sys/devices/system/cpu/cpu$c/cpufreq/scaling_max_freq 2>/dev/null)"
	done
}

find_gpu() {
	for p in $R/sys/devices/14ac0000.mali $R/sys/class/misc/mali0/device $R/sys/devices/platform/14ac0000.mali; do
		[ -e $p/volt_table ] && { echo $p; return; }
	done
}

default_mv() {
	case $1 in
	1539|1716) echo 0 ;;
	1794) echo 831.25 ;;
	1820) echo 837.5 ;;
	1846) echo 856.25 ;;
	1872) echo 875 ;;
	esac
}

# 856.25 -> 856250
to_uv() {
	case $1 in
	*.*) f=${1#*.}000; f=$(echo "$f" | cut -c1-3); echo "${1%.*}$f" ;;
	*) echo "${1}000" ;;
	esac
}

try() {
	mhz=$1; mv=${2:-$(default_mv $1)}
	[ -n "$mv" ] || { echo "Speeds: 1794 1820 1846 1872"; exit 1; }
	[ "$mhz" -ge 1794 ] || { echo "Speeds: 1794 1820 1846 1872"; exit 1; }
	say "trying $mhz MHz at $mv mV"
	echo "$mhz $(to_uv $mv)" > $K/ram || { say "  the kernel refused it"; exit 1; }
	$D/ramcheck $SEC > $D/ramcheck.out 2>&1; rc=$?
	cat $D/ramcheck.out; cat $D/ramcheck.out >> $LOG; sync
	[ $rc = 0 ] && say "  $mhz MHz: clean" || say "  $mhz MHz: NOT clean"
	return $rc
}

compare() {
	[ $# = 0 ] && set -- 1539 1716 1872
	list=
	for s in "$@"; do
		mhz=${s%%:*}
		case $s in *:*) mv=${s#*:} ;; *) mv=$(default_mv $mhz) ;; esac
		[ -n "$mv" ] || { echo "Speeds: 1539 1716 1820 1846 1872"; exit 1; }
		list="$list $mhz:$(to_uv $mv)"
	done
	say "comparing 1794 MHz with: $*"
	$D/ramcmp ${ROUNDS:-12} $list > $D/ramcmp.out 2>&1
	echo stock > $K/ram
	cat $D/ramcmp.out; cat $D/ramcmp.out >> $LOG; sync
}

case "$1" in
"") show ;;
compare) shift; compare "$@"; say "  back at stock" ;;
try) try $2 $3; rc=$?; echo stock > $K/ram; say "  back at stock"; exit $rc ;;
keep) try $2 $3 || { echo stock > $K/ram; say "  back at stock"; exit 1; }; say "  stays on until the next restart" ;;
stock) echo stock > $K/ram && say "RAM at stock" ;;
*) sed -n '2,13p' "$0" ;;
esac
