#!/bin/bash
#
# run_tests.sh
#
# BMC64 - A bare metal Commodore emulator for Raspberry Pi
# Copyright (C) 2026 aminch <https://github.com/aminch>
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.
#
# Modified for BMA800XL from BMC64's tools/profiles_test/run_tests.sh:
# run by build_sdcard.sh and CI instead of make_all.sh and the Makefile.
#
# Modified for BMCoco: also builds src/settings.c.
#
# Builds the profiles tests (src/profiles/) with the PC's C compiler and
# runs them. The Pi's SD card layer (src/sdcard/sd_fs_fatfs.c) is swapped
# for one that uses a temporary folder on the PC
# (tools/sdcard/sd_fs_posix.c).
#

cd "$(dirname "$0")/../.." || exit 1

CC="${PROFILES_TEST_CC:-cc}"
OUT="$(mktemp -d)" || exit 1
trap 'rm -rf "$OUT"' EXIT
BIN="$OUT/profiles_test"

if ! command -v "$CC" >/dev/null 2>&1
then
       echo "A host C compiler is required for the profiles tests" >&2
       exit 1
fi

"$CC" -std=gnu11 -Wall -Wextra -Werror -Isrc/profiles \
       tools/profiles_test/profiles_test.c tools/sdcard/sd_fs_posix.c \
       src/sdcard/sd_fs_file.c src/settings.c src/profiles/*.c -o "$BIN" || exit 1
"$BIN"
