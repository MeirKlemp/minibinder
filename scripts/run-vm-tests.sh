#!/usr/bin/env bash
# Run the driver tests in a VM, so that a driver bug can't take the host down.
#
#   scripts/run-vm-tests.sh                  run everything
#   scripts/run-vm-tests.sh 'Mmap*'          run what matches a gtest filter
#
# Boots the kernel in KDIR with the host's root filesystem, read-only. A test fails if
# the test itself does, or if the kernel reports a bug, such as KASAN or lockdep, while
# it runs, or if the module doesn't unload cleanly afterwards. If a test crashes the
# kernel or leaves something behind, a new VM continues after it.
#
# "make test-vm" builds everything first.
#
# Needs qemu, and a kernel with these built in: 9P_FS, NET_9P_VIRTIO, VIRTIO_PCI,
# SERIAL_8250_CONSOLE, DEBUG_FS. KASAN, PROVE_LOCKING and DEBUG_KMEMLEAK find the most bugs.
#
# Knobs:
#   KDIR=/path/to/linux   the kernel to boot
#   VM_JOBS=1             how many VMs to split the tests over
#   VM_CPUS=2 VM_MEMORY=1G VM_TIMEOUT=600    for each VM

set -u

top=$(cd "$(dirname "$0")/.." && pwd)
KDIR=${KDIR:-$top/../../linux}
filter=${1:-*}

case $filter$top in
*[[:space:]\"]*)
	echo "run-vm-tests: spaces and quotes aren't supported in the filter or path" >&2
	exit 2
	;;
esac

# The kernel command line can't be longer than 2048.
if [ ${#filter} -gt 1000 ]; then
	echo "run-vm-tests: the filter is too long" >&2
	exit 2
fi

for f in "$KDIR/arch/x86/boot/bzImage" "$top/driver/minibinder.ko" \
	"$top/tests/build/driver_tests"; do
	if [ ! -e "$f" ]; then
		echo "run-vm-tests: $f is missing, run make test-vm" >&2
		exit 2
	fi
done

if [ "${VM_JOBS:-1}" -gt 1 ]; then
	dir=$(mktemp -d)
	trap 'rm -rf "$dir"' EXIT
	pids=()
	for ((i = 0; i < VM_JOBS; i++)); do
		SHARD=$i SHARDS=$VM_JOBS VM_JOBS=1 "$0" "$filter" > "$dir/$i" 2>&1 &
		pids+=($!)
	done
	rc=0
	for i in "${!pids[@]}"; do
		wait "${pids[i]}" || rc=1
		cat "$dir/$i"
	done
	exit $rc
fi

log=$(mktemp)
trap 'rm -f "$log"' EXIT

boot()
{
	timeout "${VM_TIMEOUT:-600}" qemu-system-x86_64 \
		-accel kvm -accel tcg -cpu max \
		-smp "${VM_CPUS:-2}" -m "${VM_MEMORY:-1G}" \
		-display none -monitor none -serial stdio -no-reboot \
		-kernel "$KDIR/arch/x86/boot/bzImage" \
		-fsdev local,id=root,path=/,security_model=none,readonly=on,multidevs=remap \
		-device virtio-9p-pci,fsdev=root,mount_tag=/dev/root \
		-append "console=ttyS0 quiet root=/dev/root rootfstype=9p \
rootflags=trans=virtio,version=9p2000.L,msize=512000 ro \
init=$top/scripts/vm-init.sh oops=panic panic=-1 kasan_multi_shot \
MINIB_DIR=$top MINIB_FILTER=$filter MINIB_SKIP=$1 MINIB_SHARD=${SHARD:-0} MINIB_SHARDS=${SHARDS:-1}" < /dev/null 2>&1 | stdbuf -oL tr -d '\r'
}

passed=0
failed=()
skip=0
while :; do
	running=
	ended=
	reboot=
	: > "$log"
	while IFS= read -r line; do
		case $line in
		*@@RUN\ *)
			running=${line#*@@RUN }
			: > "$log"
			;;
		*@@PASS\ *)
			passed=$((passed + 1))
			echo "ok    ${running#* }"
			running=
			;;
		*@@FAIL\ *)
			failed+=("${running#* }")
			echo "FAIL  ${running#* }"
			sed 's/^/      /' "$log"
			running=
			;;
		*@@ERROR\ *)
			cat "$log"
			echo "run-vm-tests: ${line#*@@ERROR }" >&2
			exit 2
			;;
		*@@END*) ended=y ;;
		*)
			printf '%s\n' "$line" >> "$log"
			# The guest powers off after this test.
			case $line in *"didn't unload cleanly"*) reboot=${running%% *} ;; esac
			;;
		esac
	done < <(boot "$skip")

	[ -n "$ended" ] && break
	if [ -n "$reboot" ]; then
		skip=$reboot
		continue
	fi
	if [ -z "$running" ]; then
		tail -n 40 "$log"
		echo "run-vm-tests: the VM stopped outside of a test" >&2
		exit 2
	fi

	# The kernel died in the middle of a test.
	failed+=("${running#* } (kernel crash)")
	echo "FAIL  ${running#* } (kernel crash)"
	head -n 80 "$log" | sed 's/^/      /'
	skip=${running%% *}
	case $skip in *[!0-9]*) break ;; esac
done

if [ $((passed + ${#failed[@]})) -le 1 ] && [ "$skip" = 0 ] && [ -z "${SHARDS-}" ]; then
	echo "run-vm-tests: no test matches $filter" >&2
	exit 2
fi

echo
echo "$passed passed, ${#failed[@]} failed"
[ ${#failed[@]} -eq 0 ] && exit 0
printf '  %s\n' "${failed[@]}"
exit 1
