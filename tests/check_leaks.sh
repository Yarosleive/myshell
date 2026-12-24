#!/bin/sh
set -eu

project_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
tmp_dir=$(mktemp -d "${TMPDIR:-/tmp}/myshell-leaks.XXXXXX")
trap 'rm -rf "$tmp_dir"' EXIT HUP INT TERM
mkdir -p "$tmp_dir/tests"

cc=${CC:-cc}
if command -v valgrind >/dev/null 2>&1; then
    "$cc" -std=c23 -Wall -Wextra -D_POSIX_C_SOURCE=200809L -g \
        -I"$project_root/inc" -o "$tmp_dir/mysh" "$project_root"/src/*.c "$project_root"/src/arithmetic/*.c
    cd "$tmp_dir"
    valgrind --leak-check=full --show-leak-kinds=all \
        --errors-for-leak-kinds=definite,indirect,possible \
        --track-fds=yes --error-exitcode=99 \
        ./mysh < "$project_root/tests/leak_commands.txt"
elif command -v leaks >/dev/null 2>&1; then
    "$cc" -std=c23 -Wall -Wextra -D_POSIX_C_SOURCE=200809L -g \
        -I"$project_root/inc" -o "$tmp_dir/mysh" "$project_root"/src/*.c "$project_root"/src/arithmetic/*.c
    cd "$tmp_dir"
    leaks --atExit -- "$tmp_dir/mysh" < "$project_root/tests/leak_commands.txt"
else
    "$cc" -std=c23 -Wall -Wextra -D_POSIX_C_SOURCE=200809L \
        -g -fsanitize=address,undefined \
        -I"$project_root/inc" -o "$tmp_dir/mysh" "$project_root"/src/*.c "$project_root"/src/arithmetic/*.c
    cd "$tmp_dir"
    ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 \
    UBSAN_OPTIONS=halt_on_error=1 \
        ./mysh < "$project_root/tests/leak_commands.txt"
    echo "Leak detection is unavailable here; this run checked address and undefined behavior errors only."
fi
