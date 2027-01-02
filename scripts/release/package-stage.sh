# What the packaging scripts share: one program, ready to ship. Sourced, not run.
#
#   . "$root/scripts/release/package-stage.sh"
#   stage_program <build> <program> <directory> <platform>
#
# Every program is one file with all it reads inside (MONO_SINGLE_FILE), so that file is all
# there is to stage. `package_failed` ends the script that sourced this.

package_failed() {
	printf '%s\n' "$@" >&2
	exit 1
}

# The name of a program's file on a platform.
program_file() {
	case $2 in
		windows-*) echo "$1.exe" ;;
		*)         echo "$1" ;;
	esac
}

# Takes the debug information out of a program. The presets that ship are built with it, and it
# is many times the size of the program: something a player downloads and never opens.
# `--strip-debug` rather than a full strip, so `.symtab` survives and a backtrace still names
# functions. Nothing is published in its place: the tag builds the same program again.
strip_program() {
	local file=$1 platform=$2 tool
	case $platform in
		windows-*)
			# mingw-w64 puts DWARF inside the PE, and a Linux host's own `strip` refuses that
			# file, so the cross one comes first. MSVC keeps a .pdb beside the program, which is
			# not staged, so a machine with no such tool has nothing to remove.
			for tool in ${STRIP:-} x86_64-w64-mingw32-strip strip; do
				command -v "$tool" > /dev/null 2>&1 || continue
				"$tool" --strip-debug "$file" || echo "  $tool could not strip $file" >&2
				return 0
			done
			echo "no strip found - shipping $file as it is." >&2
			;;
		macos-*) strip -S "$file" ;;
		*)       strip --strip-debug "$file" ;;
	esac
}

# Copies one built program into <directory>, checked and stripped.
stage_program() {
	local build=$1 program=$2 directory=$3 platform=$4
	local file
	file=$(program_file "$program" "$platform")
	[ -f "$build/$program/$file" ] || package_failed "not staged in $build: $program" \
		"  Build every program before packaging it."
	# Otherwise the program needs the files that the build put beside it.
	grep -q '^MONO_SINGLE_FILE:[A-Z]*=ON$' "$build/CMakeCache.txt" ||
		package_failed "$build is not a single file build." \
			"  Configure with -DMONO_SINGLE_FILE=ON, which the release preset does."
	# A test hook forces a fault or overrides an output, so no download may hold one.
	"$(command -v python3 || command -v python)" "$root/scripts/checks/hooks-doc.py" \
		--absent-from "$build/$program/$file"
	mkdir -p "$directory"
	cp "$build/$program/$file" "$directory/$file"
	strip_program "$directory/$file" "$platform"
}

# The licence travels with the programs or the licence is not served: the engine's and the
# notices of what it is built from.
stage_notices() {
	cp "$root/LICENSE" "$root/docs/THIRD_PARTY_NOTICES.md" "$1/"
	printf '%s\n' "$version" > "$1/VERSION"
}

# Writes $work/<name> to an archive. `cmake -E tar` is the one archiver that is surely on a
# machine that has just finished a CMake build, git-bash on Windows included.
archive_stage() {
	local work=$1 name=$2 archive=$3
	case $archive in
		*.zip) (cd "$work" && cmake -E tar cf "$archive" --format=zip -- "$name") ;;
		*)     (cd "$work" && cmake -E tar czf "$archive" -- "$name") ;;
	esac
}

archive_extension() {
	case $1 in
		windows-*) echo zip ;;
		*)         echo tar.gz ;;
	esac
}
