#!/bin/bash
# PID 1 of the VM that run-vm-tests.sh boots. The host's root filesystem is mounted
# read-only. Runs every test in its own process, and reports to the host with lines that
# start with "@@". The MINIB_* variables come from the kernel command line.

export PATH=/usr/sbin:/usr/bin HOME=/tmp
mount -t proc proc /proc
mount -t sysfs sys /sys
mount -t debugfs debugfs /sys/kernel/debug
mount -t tmpfs tmpfs /run
mount -t tmpfs tmpfs /tmp
ln -s /proc/self/fd /dev/fd

# A kernel report that means a bug, whatever the test itself says.
BAD='WARNING:|BUG:|BUG |KASAN|UBSAN|Oops|general protection|refcount_t|deadlock|lock held|invalid wait context|suspicious RCU|blocked for more|VM_FAULT_OOM|Objects remaining|unreferenced object|pagealloc: |Bad pagetable|detected stall|detected expedited stall'

report_kernel()
{
	dmesg > /run/dmesg
	dmesg --clear
	grep -qE "$BAD" /run/dmesg || return 1
	# Which caches leaked, as the full report of each is long.
	grep 'Objects remaining' /run/dmesg
	grep -vE '^\[ *[0-9.]+\] minibinder: (open by|minib_)' /run/dmesg | head -n 60
}

# Stays in memory, as the root filesystem is slow.
cp "$MINIB_DIR/tests/build/driver_tests" /run/tests
cp "$MINIB_DIR/driver/minibinder.ko" /run/minibinder.ko
kmemleak=/sys/kernel/debug/kmemleak

dmesg --clear
dmesg --console-off
if ! insmod /run/minibinder.ko; then
	dmesg
	echo "@@ERROR could not load minibinder.ko, was it built for this kernel?"
	echo o > /proc/sysrq-trigger
	sleep 10
fi
dmesg --clear
[ -w $kmemleak ] && echo scan=off > $kmemleak && echo clear > $kmemleak

i=0
suite=
while read -r line; do
	line=${line%%#*}
	case $line in
	*.) suite=$line; continue ;;
	*.\ *) suite=${line%% *}; continue ;;
	esac
	name=$suite${line%% *}
	i=$((i + 1))
	[ $i -le "${MINIB_SKIP:-0}" ] && continue
	[ $((i % ${MINIB_SHARDS:-1})) -ne "${MINIB_SHARD:-0}" ] && continue

	echo "@@RUN $i $name"
	# So that WARN_ON_ONCE warns once per test.
	echo 1 > /sys/kernel/debug/clear_warn_once
	timeout -k 2 20 /run/tests --gtest_filter="$name" > /run/out 2>&1 < /dev/null
	rc=$?
	result=PASS
	if [ $rc -ne 0 ]; then
		result=FAIL
		[ $rc -eq 124 ] || [ $rc -eq 137 ] && echo "timed out"
		grep -vE '^(\[(=+|-+| RUN  | +OK |  PASSED  |  FAILED  )|Note: |Running main|$| *1 FAILED TEST)' /run/out
	fi
	if report_kernel; then
		result=FAIL
	fi

	# Unloading checks that the test left no objects behind.
	unloaded=y
	if ! rmmod minibinder || report_kernel; then
		result=FAIL
		unloaded=
		echo "the module didn't unload cleanly"
	fi
	echo "@@$result $i $name"
	if [ -z "$unloaded" ]; then
		# Its caches are still there, so it can't be loaded again.
		sleep 0.2
		echo o > /proc/sysrq-trigger
		sleep 10
	fi
	insmod /run/minibinder.ko
	dmesg --clear
done < <(/run/tests --gtest_list_tests --gtest_filter="${MINIB_FILTER:-*}" | sed 's/^  *//;/^Running main/d')

# kmemleak only reports what is older than 5 seconds.
if [ -w $kmemleak ]; then
	echo "@@RUN leak memory leaks"
	sleep 6
	echo scan > $kmemleak
	echo scan > $kmemleak
	# The names of the module's functions are gone after a reload.
	if grep -qE 'minib|comm "tests"' $kmemleak; then
		cat $kmemleak | head -n 60
		echo "@@FAIL leak memory leaks"
	else
		echo "@@PASS leak memory leaks"
	fi
	dmesg --clear
fi

echo "@@END"
echo o > /proc/sysrq-trigger
sleep 10
