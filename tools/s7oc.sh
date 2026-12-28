#!/system/bin/sh
# Test tool for the Insomniac S7 test kernel (Exynos 8890). Needs root.
#   s7oc.sh                 shows speeds, voltages and heat, changes nothing
#   s7oc.sh try 1820        sets the RAM to one speed, checks it, back to stock
#   s7oc.sh try 1820 850    the same with your own voltage in mV
#   s7oc.sh keep 1820 [mV]  sets it, checks it and leaves it on until the restart
#   s7oc.sh climb 831.25    goes up from 1794 to 2080 MHz in steps of 26 at one
#                           voltage, 20 seconds each, and stops at the first
#                           step with errors. "climb 831.25 1950" starts there.
#   s7oc.sh last            the end of the log, after a freeze
#   s7oc.sh compare         1539, 1716 and 1872 MHz against stock, about a minute
#   s7oc.sh compare 1820    the same for your own list. Only after a clean try.
#   s7oc.sh compare 1872:860    with your own voltage in mV
#   s7oc.sh compare 1794+988    with a faster bus between CPU and RAM
#                           1539 and 1716 are Samsung's own slower speeds
#   s7oc.sh compare 1794+x400   with the crossbar at 400 MHz (stock 528)
#   s7oc.sh gpu             the same with the GPU doing the work: 1539, 1950 and
#                           the GPU's faster way, each against stock
#   s7oc.sh gpu 1872:850+gpu    your own list, +gpu: with the faster way
#   s7oc.sh gpu 1950:850+64     +64: with 64 open requests for the GPU
#   s7oc.sh traffic         16, 64, 128 and 1024 open requests against stock (32)
#   s7oc.sh traffic 64      sets it and leaves it on until the restart
#   s7oc.sh crossbar        400 and 468 MHz against stock (528), RAM stays at 1794
#   s7oc.sh crossbar 624    checks 624 with CPU and GPU, then against stock
#   s7oc.sh crossbar 624 988    the same with the CPU's bus at 988, that makes
#                           the crossbar 659 (962: 641, 1014: 676, 1040: 693)
#   s7oc.sh crossbar 624 keep   checks it and leaves it on until the restart
#   s7oc.sh gpu 1950:850+x624   +x624: with the crossbar at 624
#   s7oc.sh bus 936 gpu     the GPU's way to the RAM at 936 instead of 800 MHz
#   s7oc.sh bus 962         the CPU's way at 962 instead of 936 MHz
#   s7oc.sh bus 962 gpu     both at 962 (steps: 936 962 988 1014 1040)
#                           checks it and leaves it on until the restart
#   s7oc.sh stock           RAM and bus back to stock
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
	[ ! -e $K/gpu_requests ] || say "GPU's open requests (limit, port 0, port 1): $(cat $K/gpu_requests)"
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

check() {
	$D/ramcheck $SEC > $D/ramcheck.out 2>&1; rc=$?
	cat $D/ramcheck.out; cat $D/ramcheck.out >> $LOG; sync
	return $rc
}

speeds() { echo "Speeds: 1794 1820 1846 1872, above that up to 2080 only with your own voltage, like: try 1898 850"; exit 1; }

# with a lower limit left over the test would run at that speed and prove nothing
full_speed() {
	m=$R/sys/class/devfreq/17000010.devfreq_mif/max_freq
	[ -e $m ] || return 0
	[ "$(cat $m)" -ge 1794000 ] || { say "RAM limit was $(cat $m), back to 1794000"; echo 1794000 > $m; }
}

try() {
	mhz=$1; mv=${2:-$(default_mv $1)}
	[ -n "$mv" ] || speeds
	[ "$mhz" -ge 1794 ] || speeds
	full_speed
	say "trying $mhz MHz at $mv mV"
	echo "$mhz $(to_uv $mv)" > $K/ram || { say "  the kernel refused it"; exit 1; }
	check; rc=$?
	say "  $(sed -n 2p $K/ram)"
	[ $rc = 0 ] && say "  $mhz MHz at $mv mV: clean" || say "  $mhz MHz at $mv mV: NOT clean"
	return $rc
}

climb() {
	[ -n "$1" ] || { echo "Which voltage? Like: climb 831.25"; exit 1; }
	best=none; step=${2:-1794}
	while [ $step -le 2080 ]; do
		try $step $1 || break
		best=$step; step=$((step + 26))
	done
	echo stock > $K/ram
	say "== at $1 mV: highest clean step $best MHz. Back at stock."
}

all_stock() {
	[ ! -e $K/crossbar ] || echo 528 > $K/crossbar
	echo stock > $K/ram
	[ ! -e $K/bus ] || echo "936 0" > $K/bus
	[ ! -e $K/gpu_requests ] || echo 32 > $K/gpu_requests
}

# leaves the RAM speed as it is
way() {
	mhz=$1; gpu=0; [ "$2" = gpu ] && gpu=1
	[ -e $K/bus ] || { echo "Test 1 can't do this, it needs the test 2 kernel."; exit 1; }
	case $mhz in 936|962|988|1014|1040) ;; *) echo "Steps: 936 962 988 1014 1040"; exit 1 ;; esac
	say "trying the bus at $mhz MHz$([ $gpu = 1 ] && echo ", the GPU's way too")"
	echo "$mhz $gpu" > $K/bus || { say "  the kernel refused it"; exit 1; }
	if check; then
		say "  bus $mhz MHz: clean, stays on until the next restart"
	else
		all_stock; say "  bus $mhz MHz: NOT clean, RAM and bus back at stock"; exit 1
	fi
}

compare() {
	[ $# = 0 ] && set -- 1539 1716 1872
	list=
	for s in "$@"; do
		x=; case $s in *+x[0-9]*) x=:${s##*+x}; s=${s%+x*} ;; esac
		way=; case $s in *+*) way=:${s#*+}; s=${s%+*} ;; esac
		[ -z "$x" ] || way=${way:-:936}$x
		mhz=${s%%:*}
		case $s in *:*) mv=${s#*:} ;; *) mv=$(default_mv $mhz) ;; esac
		[ -n "$mv" ] || { echo "Speeds: 1539 1716 1794 1820 1846 1872"; exit 1; }
		list="$list $mhz:$(to_uv $mv)$way"
	done
	say "comparing 1794 MHz with: $*"
	$D/ramcmp ${ROUNDS:-12} $list > $D/ramcmp.out 2>&1
	all_stock
	cat $D/ramcmp.out; cat $D/ramcmp.out >> $LOG; sync
}

gpu() {
	[ $# = 0 ] && set -- 1539 1794+gpu 1950:831.25 1950:831.25+gpu
	full_speed
	list=
	for s in "$@"; do
		way=0; req=; x=
		case $s in *+x[0-9]*) x=${s##*+x}; s=${s%+x*}; req=:0:$x
			case $x in *+*) req=:0:${x%+*}:${x#*+} ;; esac ;; esac
		case $s in *+[0-9]*) req=:${s##*+}${req#:0}; s=${s%+*} ;; esac
		case $s in *+gpu) way=1; s=${s%+gpu} ;; esac
		case $s in 1794) uv=0 ;; *:*) uv=$(to_uv ${s#*:}) ;; *) uv=$(to_uv "$(default_mv $s)") ;; esac
		[ "$uv" != 000 ] || speeds
		list="$list ${s%%:*}:$uv:$way$req"
	done
	say "the GPU works, 1794 MHz against: $*"
	$D/gpubw ${ROUNDS:-10} $list > $D/gpubw.out 2>&1
	all_stock
	cat $D/gpubw.out; cat $D/gpubw.out >> $LOG; sync
}

traffic() {
	[ -e $K/gpu_requests ] || { echo "This needs the test 6 kernel."; exit 1; }
	[ -n "$1" ] || { gpu 1794+16 1794+64 1794+128 1794+1024; return; }
	echo $1 > $K/gpu_requests || { echo "8 to 1024, stock is 32"; exit 1; }
	say "GPU's open requests: $(cat $K/gpu_requests), stays on until the next restart"
}

# the GPU does the work, the crossbar carries its data
crossbar() {
	[ -e $K/crossbar ] || { echo "This needs the test 7 kernel."; exit 1; }
	[ -n "$1" ] || { gpu 1794+x400 1794+x468; say "  back at stock"; return; }
	xb=$1; bus=936; keep=
	case $xb in 400|468|528|624) ;; *) echo "Steps: 400 468 528 624"; exit 1 ;; esac
	case $2 in 936|962|988|1014|1040) bus=$2; shift ;; esac
	[ "$2" = keep ] && keep=1
	say "trying the crossbar at $xb, bus $bus"
	gpu 1794+x$xb+$bus
	grep "wrong data" $D/gpubw.out | grep -qv "wrong data: 0$" && { say "  crossbar $xb, bus $bus: NOT clean, back at stock"; exit 1; }
	[ "$(grep -c "wrong data: 0$" $D/gpubw.out)" = 2 ] || { say "  the test did not finish, back at stock"; exit 1; }
	[ -n "$keep" ] || { say "  crossbar $xb, bus $bus: clean, back at stock"; return; }
	echo "$bus 0" > $K/bus && echo $xb > $K/crossbar || { all_stock; say "  the kernel refused it"; exit 1; }
	say "  crossbar $xb, bus $bus: clean, stays on until the next restart"
}

case "$1" in
"") show ;;
crossbar) crossbar "$2" "$3" "$4" ;;
gpu) shift; gpu "$@"; say "  back at stock" ;;
compare) shift; compare "$@"; say "  back at stock" ;;
try) try $2 $3; rc=$?; echo stock > $K/ram; say "  back at stock"; exit $rc ;;
climb) climb $2 $3 ;;
last) tail -n ${2:-12} $LOG ;;
keep) try $2 $3 || { echo stock > $K/ram; say "  back at stock"; exit 1; }; say "  stays on until the next restart" ;;
bus) way "$2" "$3" ;;
traffic) traffic "$2"; [ -n "$2" ] || say "  back at stock" ;;
stock) all_stock; say "everything at stock" ;;
*) sed -n '2,35p' "$0" ;;
esac
