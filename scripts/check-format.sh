#!/usr/bin/env bash
# Style gate for minibinder: clang-format everywhere, plus checkpatch.pl.
#
#   scripts/check-format.sh            check the working tree
#   scripts/check-format.sh --staged   check the staged content (pre-commit)
#   scripts/check-format.sh --fix      reformat in place (clang-format only)
#
# The tree has two styles, and each half is checked against its own rules:
#
#   driver/, include/uapi/            kernel style, clang-format + checkpatch
#   libminibinder/, samples/ (C++),   4-space attached-brace style, clang-format
#   libminibinder_old/, tests/,       only -- checkpatch enforces kernel style
#   samples_old/                      and has nothing to say about userspace
#
# In --staged mode checkpatch runs in patch mode, so it only judges the lines
# the commit actually adds. Elsewhere it runs in whole-file mode, which also
# reports pre-existing nits.
#
# Knobs:
#   CLANG_FORMAT=clang-format-18   pick a different formatter binary
#   KDIR=/path/to/linux            where to find scripts/checkpatch.pl
#   CHECKPATCH=/path/checkpatch.pl override the script outright
#   SKIP_CHECKPATCH=1              clang-format only
#   CHECKPATCH_IGNORE=...          checkpatch checks to exempt
#
# Missing tools are reported and skipped, never treated as a failure.

set -u

top=$(git rev-parse --show-toplevel) || exit 1
cd "$top" || exit 1

CLANG_FORMAT=${CLANG_FORMAT:-clang-format}
KDIR=${KDIR:-$top/../../linux}
CHECKPATCH=${CHECKPATCH:-$KDIR/scripts/checkpatch.pl}

# checkpatch applies to the kernel-style half only.
KERNEL_PATHS=(driver include/uapi)
USER_PATHS=(libminibinder libminibinder_old tests samples samples_old)

# FILE_PATH_CHANGES asks whether MAINTAINERS needs updating, which fires on
# every added file and means nothing out of tree.
CHECKPATCH_IGNORE=${CHECKPATCH_IGNORE:-FILE_PATH_CHANGES}

mode=worktree
case ${1-} in
--staged)	mode=staged ;;
--fix)		mode=fix ;;
"")		;;
*)
	echo "usage: ${0##*/} [--staged|--fix]" >&2
	exit 2
	;;
esac

# List the C/C++ sources and headers under the given pathspecs that this run should judge:
# what the commit touches in --staged mode, everything tracked or newly added
# otherwise.
list_files()
{
	if [ "$mode" = staged ]; then
		git diff --cached --name-only --diff-filter=ACMR -z -- "$@"
	else
		git ls-files -z --cached --others --exclude-standard -- "$@"
	fi | tr '\0' '\n' | grep -E '\.(c|h|cpp|cc|hpp|hh)$'
}

mapfile -t kfiles < <(list_files "${KERNEL_PATHS[@]}")
mapfile -t ufiles < <(list_files "${USER_PATHS[@]}")
files=("${kfiles[@]}" "${ufiles[@]}")

[ ${#files[@]} -eq 0 ] && exit 0

if [ "$mode" = fix ]; then
	if ! command -v "$CLANG_FORMAT" >/dev/null 2>&1; then
		echo "check-format: $CLANG_FORMAT not found" >&2
		exit 1
	fi
	"$CLANG_FORMAT" -i -- "${files[@]}" || exit 1
	echo "reformatted ${#files[@]} file(s); run 'make check-format' for checkpatch"
	exit 0
fi

rc=0

# --- clang-format -------------------------------------------------------

if command -v "$CLANG_FORMAT" >/dev/null 2>&1; then
	bad=()
	for f in "${files[@]}"; do
		if [ "$mode" = staged ]; then
			# Judge the staged blob, not the working tree, so a
			# partially staged file is checked as it will land.
			content=$(git show ":$f")
		else
			content=$(cat -- "$f")
		fi

		formatted=$(printf '%s\n' "$content" |
			"$CLANG_FORMAT" --assume-filename="$f") || exit 1

		[ "$content" = "$formatted" ] && continue

		bad+=("$f")
		diff -u --label "a/$f" --label "b/$f" \
			<(printf '%s\n' "$content") \
			<(printf '%s\n' "$formatted")
	done

	if [ ${#bad[@]} -ne 0 ]; then
		echo >&2
		echo "clang-format: formatting errors in:" >&2
		printf '  %s\n' "${bad[@]}" >&2
		rc=1
	fi
else
	echo "check-format: $CLANG_FORMAT not found; skipping format check" >&2
fi

# --- checkpatch.pl ------------------------------------------------------

# Args are the files to check. Patch mode in a pre-commit run, whole-file mode
# otherwise.
run_checkpatch()
{
	local args
	[ $# -eq 0 ] && return 0

	args=(--no-signoff --no-tree --quiet)
	[ -n "$CHECKPATCH_IGNORE" ] && args+=("--ignore=$CHECKPATCH_IGNORE")

	if [ "$mode" = staged ]; then
		git diff --cached -- "$@" | "$CHECKPATCH" "${args[@]}" -
	else
		"$CHECKPATCH" "${args[@]}" -f "$@"
	fi
}

if [ -n "${SKIP_CHECKPATCH-}" ]; then
	:
elif [ ! -x "$CHECKPATCH" ]; then
	echo "check-format: $CHECKPATCH not found; skipping checkpatch" >&2
	echo "              (set KDIR or CHECKPATCH to point at a kernel tree)" >&2
else
	run_checkpatch "${kfiles[@]}" || rc=1
fi

if [ $rc -ne 0 ]; then
	echo >&2
	echo "Fix formatting with:  make format     (then re-stage: git add -u)" >&2
	echo "checkpatch nits must be fixed by hand." >&2
	echo "Bypass everything:    git commit --no-verify" >&2
fi

exit $rc
