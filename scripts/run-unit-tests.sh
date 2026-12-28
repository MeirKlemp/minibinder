#!/usr/bin/env bash
# Run the unit tests, each in its own process, so that a crash or a sanitizer report only
# fails the test it belongs to, and no test sees the library's state from another.
#
#   scripts/run-unit-tests.sh [gtest filter]

set -u

tests=$(cd "$(dirname "$0")/.." && pwd)/tests/build/unit_tests
export tests

mapfile -t names < <("$tests" --gtest_list_tests --gtest_filter="${1:-*}" | awk '
	/^Running main/ { next }
	/^[^ ]/ { suite = $1; next }
	{ print suite $1 }')
if [ ${#names[@]} -eq 0 ]; then
	echo "run-unit-tests: no test matches ${1:-*}" >&2
	exit 2
fi

run_one()
{
	local out
	if out=$(timeout 60 "$tests" --gtest_brief=1 --gtest_filter="$1" 2>&1); then
		return 0
	fi
	printf 'FAIL  %s\n%s\n' "$1" "$(sed 's/^/      /' <<< "$out")"
	return 1
}
export -f run_one

if printf '%s\0' "${names[@]}" | xargs -0 -P "$(nproc)" -I{} bash -c 'run_one "$1"' _ {}; then
	echo "${#names[@]} passed"
else
	echo "some of the ${#names[@]} tests failed"
	exit 1
fi
