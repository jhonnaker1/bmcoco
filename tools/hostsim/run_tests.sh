#!/bin/bash
#
# run_tests.sh
#
# BMA800XL - A bare metal Atari 800XL emulator for Raspberry Pi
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
# Modified for BMCoco.
#
# Runs the emulator port on the PC (see host_sim.c) through a set of
# scripted tests and checks the results.
#
#   tools/hostsim/run_tests.sh
#   BMCOCO_ROMS=/path/to/roms tools/hostsim/run_tests.sh
#
# The tests run a small stand-in ROM (make_test_rom.py), since the real
# ROMs can't be shipped. With BMCOCO_ROMS set to a folder holding real ROMs
# (bas13.rom, extbas11.rom, disk11.rom, coco3.rom), Color BASIC is tested
# too. Output, including screenshots (.ppm), goes to tools/hostsim/out/.
#

set -u

HERE=$(cd "$(dirname "$0")" && pwd)
OUT=$HERE/out
SIM=$HERE/build/bmcoco_sim

make -s -C "$HERE" -j"$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 2)" || exit 1

rm -rf "$OUT"
mkdir -p "$OUT/testroms"
python3 "$HERE/make_test_rom.py" "$OUT/testroms" > /dev/null || exit 1

FAILED=0
pass() { echo "PASS  $1"; }
fail() { echo "FAIL  $1: $2"; FAILED=$((FAILED + 1)); }

# run NAME REFRESH ROMS CMDLINE SCRIPT: runs the simulator in out/NAME, a
# stand-in SD card with ROMS as its roms folder.
run() {
    local name=$1 refresh=$2 roms=$3 cmdline=$4 script=$5
    mkdir -p "$OUT/$name"
    ln -s "$roms" "$OUT/$name/roms"
    (cd "$OUT/$name" && printf "$script" | BMCOCO_REFRESH=$refresh \
        BMCOCO_CMDLINE="root=. $cmdline" "$SIM" > log.txt 2>&1)
}

# check_log NAME REGEX MESSAGE: the log must contain REGEX
check_log() {
    if grep -Eq "$2" "$OUT/$1/log.txt"; then
        pass "$1: $3"
    else
        fail "$1" "$3 (see out/$1/log.txt)"
    fi
}

# check_audio NAME: no underruns, sound was made, every frame presented
check_audio() {
    local log=$OUT/$1/log.txt line frame presented changes
    if grep -q "audio underrun" "$log"; then
        fail "$1" "audio underrun (see out/$1/log.txt)"
    else
        pass "$1: no audio underruns"
    fi
    line=$(grep "frames presented" "$log" | tail -1)
    frame=$(echo "$line" | sed 's/.*frame \([0-9]*\):.*/\1/')
    presented=$(echo "$line" | sed 's/.*: \([0-9]*\) frames presented/\1/')
    if [ -n "$frame" ] && [ "${presented:-0}" -ge "$frame" ]; then
        pass "$1: no dropped frames ($presented/$frame)"
    else
        fail "$1" "frames presented: $line"
    fi
    changes=$(grep "changing samples" "$log" | tail -1 | sed 's/.*changing samples \([0-9]*\).*/\1/')
    if [ "${changes:-0}" -gt 0 ]; then
        pass "$1: sound output"
    else
        fail "$1" "no sound reached the output"
    fi
}

# same NAME A B / differ NAME A B: compare two screenshots of out/NAME,
# leaving out the top 60 lines, where the test ROM counts frames.
screens_equal() {
    python3 - "$1" "$2" <<'EOF'
import sys
def body(path):
    data = open(path, 'rb').read()
    fields, pos = [], 0
    while len(fields) < 4:
        while data[pos:pos + 1].isspace():
            pos += 1
        end = pos
        while not data[end:end + 1].isspace():
            end += 1
        fields.append(data[pos:end])
        pos = end
    width = int(fields[1])
    return data[pos + 1 + 60 * width * 3:]
sys.exit(0 if body(sys.argv[1]) == body(sys.argv[2]) else 1)
EOF
}
same() {
    if [ -f "$OUT/$1/$2.ppm" ] && [ -f "$OUT/$1/$3.ppm" ] && screens_equal "$OUT/$1/$2.ppm" "$OUT/$1/$3.ppm"; then
        pass "$1: $2 and $3 are the same"
    else
        fail "$1" "$2 and $3 differ"
    fi
}
differ() {
    if [ -f "$OUT/$1/$2.ppm" ] && [ -f "$OUT/$1/$3.ppm" ] && ! screens_equal "$OUT/$1/$2.ppm" "$OUT/$1/$3.ppm"; then
        pass "$1: $2 and $3 differ"
    else
        fail "$1" "$2 and $3 should differ"
    fi
}

# has_colour NAME FILE R G B MESSAGE: the screenshot has a pixel of that colour
has_colour() {
    if python3 - "$OUT/$1/$2.ppm" "$3" "$4" "$5" <<'EOF'
import sys
data = open(sys.argv[1], 'rb').read()
fields, pos = [], 0
while len(fields) < 4:
    while data[pos:pos + 1].isspace():
        pos += 1
    end = pos
    while not data[end:end + 1].isspace():
        end += 1
    fields.append(data[pos:end])
    pos = end
pixels = data[pos + 1:]
want = bytes(int(v) for v in sys.argv[2:5])
sys.exit(0 if any(pixels[i:i + 3] == want for i in range(0, len(pixels), 3)) else 1)
EOF
    then
        pass "$1: $6"
    else
        fail "$1" "$6 (no $3,$4,$5 pixel in $2.ppm)"
    fi
}

TESTROMS=$OUT/testroms

echo "Boot, locked to a 60 Hz display"
run boot 60 "$TESTROMS" "" '120 shot a.ppm\n121 shot b.ppm\n600 audio\n601 quit\n'
check_log boot "machine 59\.9[0-9] Hz, synchronised to the display" "NTSC CoCo locked to 60 Hz"
check_log boot "Tandy CoCo 2B \(NTSC|coco2bus|Colour Computer" "a CoCo 2 was chosen"
check_audio boot
if cmp -s "$OUT/boot/a.ppm" "$OUT/boot/b.ppm"; then
    fail boot "the frame counter didn't move from one frame to the next"
else
    pass "boot: a new frame every display refresh"
fi

echo "NTSC CoCo on a 50 Hz display"
run timer 50 "$TESTROMS" "" '600 audio\n601 quit\n'
check_log timer "timer paced" "falls back to timer pacing"
if grep -q "audio underrun" "$OUT/timer/log.txt"; then
    fail timer "audio underrun"
else
    pass "timer: no audio underruns"
fi

echo "PAL CoCo on a 50 Hz display"
run pal 50 "$TESTROMS" "machine=coco2b" '300 audio\n301 quit\n'
check_log pal "machine 50\.[0-9]+ Hz, synchronised to the display" "PAL CoCo locked to 50 Hz"

echo "Keyboard"
run keys 60 "$TESTROMS" "" '120 shot idle.ppm\n130 key 0x04 1\n140 shot a.ppm\n141 key 0x04 0\n150 shot idle2.ppm\n151 quit\n'
differ keys idle a
same keys idle idle2

echo "Joysticks: analog stick, D-pad, GPIO"
# Full left on the stick, the D-pad and a GPIO joystick all read X=0; half
# way on the stick reads in between.
run joy 60 "$TESTROMS" "" '120 pad 0 0\n120 axis 0 32768 32768\n140 shot centre.ppm\n150 axis 0 0 32768\n170 shot stick.ppm\n175 axis 0 16384 32768\n190 shot half.ppm\n200 axis 0 32768 32768\n200 pad 0 0x4000\n220 shot dpad.ppm\n230 pad 0 0\n230 gpio 0 0x04\n250 shot gpio.ppm\n260 gpio 0 0x10\n280 shot fire.ppm\n290 gpio 0 0\n310 shot centre2.ppm\n311 quit\n'
differ joy centre stick
differ joy stick half
differ joy centre half
same joy stick dpad
same joy dpad gpio
differ joy centre fire
same joy centre centre2

# The Arrow keys joystick (kjoy0): left arrow reads as the stick full left,
# and left Alt fires.
run kjoy 60 "$TESTROMS" "joy_right=kjoy0" '140 shot centre.ppm\n150 key 0x50 1\n170 shot left.ppm\n171 key 0x50 0\n180 key 0xe2 1\n200 shot fire.ppm\n201 key 0xe2 0\n220 shot centre2.ppm\n221 quit\n'
check_log kjoy "port 0 = Keyboard" "the arrow keys are plugged in"
cp "$OUT/joy/stick.ppm" "$OUT/kjoy/stick.ppm" 2>/dev/null
same kjoy left stick
differ kjoy centre fire
same kjoy centre centre2

echo "Start-up screen"
# With splash=1 (the simulator leaves it out otherwise, as the tests count
# frames): BMCoco's name, the VDG colours and "Starting the CoCo..." in
# orange, kept for 1.5 s, then the CoCo.
run splash 60 "$TESTROMS" "splash=1" '80 shot logo.ppm\n200 shot coco.ppm\n201 quit\n'
has_colour splash logo 255 129 0 "the start-up screen is shown"
differ splash logo coco

echo "Rotation"
# rotate=90, 180 and 270 turn the picture clockwise (a game drawn on its
# side, for a monitor turned on its side): each the picture of rotate=0
# turned, pixel for pixel. (The screenshots have each line twice.)
for r in 0 90 180 270; do
    run rotate$r 60 "$TESTROMS" "rotate=$r" '200 shot pic.ppm\n201 quit\n'
done
for r in 90 180 270; do
    if python3 - "$OUT/rotate0/pic.ppm" "$OUT/rotate$r/pic.ppm" "$r" <<'EOF'
import sys
def load(path):
    d = open(path, 'rb').read().split(b'\n', 3)
    w, h = map(int, d[1].split())
    px = d[3]
    return w, h // 2, [[px[((2 * y) * w + x) * 3:((2 * y) * w + x) * 3 + 3]
                        for x in range(w)] for y in range(h // 2)]
w, h, a = load(sys.argv[1])
tw, th, b = load(sys.argv[2])
r = int(sys.argv[3])
if r == 180:
    ok = (tw, th) == (w, h) and all(b[h - 1 - y][w - 1 - x] == a[y][x]
                                    for y in range(h) for x in range(w))
elif r == 90:
    ok = (tw, th) == (h, w) and all(b[x][h - 1 - y] == a[y][x]
                                    for y in range(h) for x in range(w))
else:
    ok = (tw, th) == (h, w) and all(b[w - 1 - x][y] == a[y][x]
                                    for y in range(h) for x in range(w))
sys.exit(0 if ok else 1)
EOF
    then
        pass "rotate$r: the picture turned $r degrees clockwise"
    else
        fail rotate$r "not the picture turned $r degrees (see out/rotate$r/pic.ppm)"
    fi
done
check_log rotate90 "view [0-9]+x[0-9]+ at 0,0 aspect 0.750" "on its side the view is 3:4"

echo "Menu"
run menu 60 "$TESTROMS" "" '120 shot before.ppm\n130 key 0x45 1\n131 key 0x45 0\n150 shot menu.ppm\n160 key 0x51 1\n161 key 0x51 0\n170 key 0x28 1\n171 key 0x28 0\n190 shot browse.ppm\n200 key 0x45 1\n201 key 0x45 0\n230 shot after.ppm\n231 quit\n'
has_colour menu menu 255 129 0 "the menu shows its selection bar"
differ menu menu browse
same menu before after
# Space ticks or clears a [ ] item: K jumps to Keyboard, Enter opens it,
# Space clears Typed Characters (saved as typed_keys=0); on Layout, an
# item to open, Space does nothing.
run menuspace 60 "$TESTROMS" "" '130 key 0x45 1\n131 key 0x45 0\n140 key 0x0e 1\n141 key 0x0e 0\n150 key 0x28 1\n151 key 0x28 0\n170 key 0x2c 1\n171 key 0x2c 0\n180 key 0x51 1\n181 key 0x51 0\n190 shot layout.ppm\n200 key 0x2c 1\n201 key 0x2c 0\n220 shot still.ppm\n221 quit\n'
if grep -q "^typed_keys=0" "$OUT/menuspace/bmcoco.cfg" 2>/dev/null; then
    pass "menuspace: Space clears a [X] item"
else
    fail menuspace "Space didn't clear Typed Characters (see out/menuspace/bmcoco.cfg)"
fi
same menuspace layout still

echo "Gamepad opens the menu"
run padmenu 60 "$TESTROMS" "" '120 pad 0 0\n130 pad 0 0x0100\n135 pad 0 0\n150 shot menu.ppm\n151 quit\n'
has_colour padmenu menu 255 129 0 "Home opens the menu"

echo "The power key (Pi 400: Fn+F10) shuts down"
run powerkey 60 "$TESTROMS" "" '150 key 0x66 1\n152 key 0x66 0\n250 quit\n'
check_log powerkey "Shutting down" "the power key while playing"
check_log powerkey "power off requested" "the power key powers off"
run powerkeymenu 60 "$TESTROMS" "" '150 key 0x45 1\n152 key 0x45 0\n180 key 0x66 1\n182 key 0x66 0\n250 quit\n'
check_log powerkeymenu "power off requested" "the power key in the menu powers off"

echo "A Pi too slow for the frame lock"
# Each frame takes 18 ms to emulate, a little over a 60 Hz refresh: locked
# to the display that would be every other refresh (half speed, the sound
# starved). BMCoco paces by the clock instead, and stretches the sound.
(mkdir -p "$OUT/slow" && ln -s "$TESTROMS" "$OUT/slow/roms" && cd "$OUT/slow" && \
    printf '2400 audio\n2401 quit\n' | BMCOCO_REFRESH=60 BMCOCO_SIM_FRAME_MS=18 \
    BMCOCO_CMDLINE="root=." "$SIM" > log.txt 2>&1)
check_log slow "longer than the display's .*timer paced until they fit" "falls back to timer pacing"
check_log slow "BMCoco: load 10[0-9]% of a frame" "logs the load"
line=$(grep "frames presented" "$OUT/slow/log.txt" | tail -1)
frame=$(echo "$line" | sed 's/.*frame \([0-9]*\):.*/\1/')
presented=$(echo "$line" | sed 's/.*: \([0-9]*\) frames presented/\1/')
if [ -n "$frame" ] && [ $((presented * 100 / frame)) -ge 80 ]; then
    pass "slow: runs at $((presented * 100 / frame))% speed (not 50%)"
else
    fail slow "speed: $line"
fi
underruns=$(grep -o 'underruns [0-9]*' "$OUT/slow/log.txt" | tail -1 | grep -o '[0-9]*')
if [ "${underruns:-9999}" -lt 300 ]; then
    pass "slow: the sound keeps going ($underruns underruns)"
else
    fail slow "$underruns sound underruns"
fi

echo "Web UI reboot request"
run reboot 60 "$TESTROMS" "" '120 webui reboot\n200 quit\n'
check_log reboot "reboot requested" "reboots"

echo "Settings are saved"
run settings 60 "$TESTROMS" "" '120 key 0x45 1\n121 key 0x45 0\n130 key 0x0e 1\n131 key 0x0e 0\n140 key 0x28 1\n141 key 0x28 0\n150 key 0x28 1\n151 key 0x28 0\n160 key 0x45 1\n161 key 0x45 0\n200 quit\n'
if grep -q "^typed_keys=0" "$OUT/settings/bmcoco.cfg" 2>/dev/null; then
    pass "settings: Keyboard > Typed Characters saved to bmcoco.cfg"
else
    fail settings "typed_keys=0 not in bmcoco.cfg"
fi

echo "Profiles"
# boot N SCRIPT: a boot of the card in out/profiles, its log in logN.txt.
boot() {
    (cd "$OUT/profiles" && printf "$2" | BMCOCO_REFRESH=60 BMCOCO_CMDLINE="root=." "$SIM" > "log$1.txt" 2>&1)
}
# press FRAME USAGE...: presses the keys, ten frames apart.
press() {
    local f=$1 k; shift
    for k in "$@"; do printf '%d key %s 1\\n%d key %s 0\\n' "$f" "$k" "$((f + 1))" "$k"; f=$((f + 10)); done
}
P=$OUT/profiles
mkdir -p "$P"
ln -s "$TESTROMS" "$P/roms"
printf 'keyboard=us\nwebui=0\nvolume=60\n' > "$P/bmcoco.cfg"
cp "$P/bmcoco.cfg" "$P/before.cfg"
# Menu, P(rofiles), N(ew from Current Settings), a name.
boot 1 "$(press 120 0x45 0x13 0x28)\n155 shot menu.ppm\n$(press 160 0x11 0x28)\n180 type My Game\n$(press 220 0x28)\n400 quit\n"
if grep -q "reboot requested" "$P/log1.txt" && grep -q "^profile=my-game" "$P/profiles/active.txt" 2>/dev/null &&
   grep -qi "^name=My Game" "$P/profiles/my-game/profile.txt"; then
    pass "profiles: a new one is made and rebooted into"
else
    fail profiles "no new profile (see out/profiles/log1.txt)"
fi
if grep -q "^volume=60" "$P/profiles/my-game/bmcoco.cfg" 2>/dev/null &&
   ! grep -q "^webui" "$P/profiles/my-game/bmcoco.cfg" && cmp -s "$P/bmcoco.cfg" "$P/before.cfg"; then
    pass "profiles: it has the settings, without the shared ones, and Main's are untouched"
else
    fail profiles "wrong settings in the new profile or in Main's bmcoco.cfg"
fi
# In the profile: Keyboard > Typed Characters off; then its page in Select.
boot 2 "$(press 120 0x45 0x0e 0x28 0x28 0x29)\n175 shot main.ppm\n$(press 180 0x13 0x28 0x28)\n215 shot select.ppm\n$(press 220 0x51 0x28)\n245 shot page.ppm\n250 quit\n"
if grep -q "^typed_keys=0" "$P/profiles/my-game/bmcoco.cfg" && cmp -s "$P/bmcoco.cfg" "$P/before.cfg"; then
    pass "profiles: a setting changed in it is only its own"
else
    fail profiles "typed_keys isn't only in the profile (see out/profiles/log2.txt)"
fi
# Select Profile, Main (the first), Switch and Reboot (above Back).
boot 3 "$(press 120 0x45 0x13 0x28 0x28 0x28 0x52)\n185 shot switch.ppm\n$(press 190 0x28)\n400 quit\n"
if grep -q "reboot requested" "$P/log3.txt" && grep -q "^profile=main" "$P/profiles/active.txt"; then
    pass "profiles: switching back to Main"
else
    fail profiles "didn't switch to Main (see out/profiles/log3.txt)"
fi
# D(elete Profile), the profile, Delete This Profile, Yes (above No).
boot 4 "$(press 120 0x45 0x13 0x28 0x07 0x28 0x28 0x52 0x28 0x52)\n215 shot delete.ppm\n$(press 220 0x28)\n260 quit\n"
if [ ! -e "$P/profiles/my-game" ] && cmp -s "$P/bmcoco.cfg" "$P/before.cfg"; then
    pass "profiles: deleted, and Main's settings are still untouched"
else
    fail profiles "not deleted (see out/profiles/log4.txt)"
fi

echo "GPIO joysticks in the menu"
# Menu, then down and fire on GPIO joystick 1: the same page as Down and
# Enter on the keyboard (Disk Drives).
run gpiomenu 60 "$TESTROMS" "gpio_joysticks=1" '120 key 0x45 1\n121 key 0x45 0\n126 shot menu.ppm\n130 gpio 0 0x02\n132 gpio 0 0\n140 gpio 0 0x10\n142 gpio 0 0\n160 shot gpio.ppm\n161 quit\n'
run keymenu 60 "$TESTROMS" "gpio_joysticks=1" '120 key 0x45 1\n121 key 0x45 0\n130 key 0x51 1\n131 key 0x51 0\n140 key 0x28 1\n141 key 0x28 0\n160 shot keys.ppm\n161 quit\n'
cp "$OUT/keymenu/keys.ppm" "$OUT/gpiomenu/keys.ppm" 2>/dev/null
differ gpiomenu menu gpio
same gpiomenu gpio keys

echo "Screen size"
# Menu, down ten to Video, down three to Screen Size, down two from 100%
# to 90%: saved as scale=0.90 (for a TV that cuts off the edges).
run size 60 "$TESTROMS" "" '120 key 0x45 1\n121 key 0x45 0\n128 key 0x51 1\n129 key 0x51 0\n130 key 0x51 1\n131 key 0x51 0\n132 key 0x51 1\n133 key 0x51 0\n134 key 0x51 1\n135 key 0x51 0\n136 key 0x51 1\n137 key 0x51 0\n138 key 0x51 1\n139 key 0x51 0\n140 key 0x51 1\n141 key 0x51 0\n142 key 0x51 1\n143 key 0x51 0\n144 key 0x51 1\n145 key 0x51 0\n146 key 0x51 1\n147 key 0x51 0\n150 key 0x28 1\n151 key 0x28 0\n160 key 0x51 1\n161 key 0x51 0\n162 key 0x51 1\n163 key 0x51 0\n164 key 0x51 1\n165 key 0x51 0\n170 key 0x28 1\n171 key 0x28 0\n175 shot sizes.ppm\n180 key 0x51 1\n181 key 0x51 0\n182 key 0x51 1\n183 key 0x51 0\n190 key 0x28 1\n191 key 0x28 0\n200 shot video.ppm\n300 quit\n'
if grep -q "^scale=0.90" "$OUT/size/bmcoco.cfg" 2>/dev/null; then
    pass "size: Video > Screen Size 90% saved as scale=0.90"
else
    fail size "scale=0.90 not in bmcoco.cfg (see out/size/log.txt)"
fi

echo "Memory"
# Menu, down seven to Memory, up two from 64K to 16K: the machine is reset
# with 16K, the choice saved, and used again at the next boot.
run memory 60 "$TESTROMS" "" '120 key 0x45 1\n121 key 0x45 0\n128 key 0x51 1\n129 key 0x51 0\n130 key 0x51 1\n131 key 0x51 0\n132 key 0x51 1\n133 key 0x51 0\n134 key 0x51 1\n135 key 0x51 0\n136 key 0x51 1\n137 key 0x51 0\n138 key 0x51 1\n139 key 0x51 0\n140 key 0x51 1\n141 key 0x51 0\n150 key 0x28 1\n151 key 0x28 0\n160 key 0x52 1\n161 key 0x52 0\n162 key 0x52 1\n163 key 0x52 0\n170 key 0x28 1\n171 key 0x28 0\n300 quit\n'
check_log memory "16K = 16K motherboard RAM" "the menu sets 16K"
if grep -q "^ram_coco2bus=16" "$OUT/memory/bmcoco.cfg" 2>/dev/null; then
    pass "memory: ram_coco2bus=16 saved to bmcoco.cfg"
else
    fail memory "ram_coco2bus=16 not in bmcoco.cfg"
fi
(cd "$OUT/memory" && printf '100 quit\n' | BMCOCO_REFRESH=60 BMCOCO_CMDLINE="root=." "$SIM" > log2.txt 2>&1)
if tail -1 "$OUT/memory/log2.txt" >/dev/null && grep "motherboard RAM" "$OUT/memory/log2.txt" | tail -1 | grep -q "16K = 16K"; then
    pass "memory: 16K again at the next boot"
else
    fail memory "the next boot didn't have 16K (see out/memory/log2.txt)"
fi

echo "Mouse"
# The Mouse in the right port: the pointer to the top left, the bottom
# right, then the left button.
run mouse 60 "$TESTROMS" "joy_right=mjoy0" '100 mouse -2000 -2000 0\n130 shot tl.ppm\n140 mouse 4000 4000 0\n170 shot br.ppm\n180 mouse 0 0 1\n210 shot fire.ppm\n220 mouse -2000 -2000 0\n250 shot tl2.ppm\n251 quit\n'
check_log mouse "port 0 = Mouse" "Mouse plugged into the right port"
differ mouse tl br
differ mouse br fire
same mouse tl tl2

echo "Hi-Res Mouse"
# A stand-in CoCo 3 ROM (make_hires_test.py) reads the right port through
# the Hi-Res Joystick Interface with OS-9's JoyDrv routine (0-639) and with
# HIRESMS (Y 0-182 at 0.89 MHz, X 0-616 at 1.79 MHz), over and over.
mkdir -p "$OUT/hiresroms"
python3 "$HERE/make_hires_test.py" "$OUT/hiresroms" > /dev/null || exit 1
# hires NAME CMDLINE: the pointer to the top left, then down and right in
# steps, then to the bottom right; prints "OS9Y OS9X HRY HRX" for each.
hires() {
    local script='100 mouse -4000 -4000 0\n' f=100 i
    for i in $(seq 1 30); do
        f=$((f + 10))
        script="$script$f peek HIRS 8\n$((f + 1)) mouse 22 14 0\n"
    done
    script="$script$((f + 10)) mouse 8000 8000 0\n$((f + 40)) peek HIRS 8\n$((f + 41)) quit\n"
    run "$1" 60 "$OUT/hiresroms" "joy_right=hjoy0 $2" "$script"
    grep "peek HIRS" "$OUT/$1/log.txt" | python3 -c '
import sys
for l in sys.stdin:
    b = [int(x, 16) for x in l.split(":")[2].split()]
    print(b[0] * 256 + b[1], b[2] * 256 + b[3], b[4], b[6] * 256 + b[7])' > "$OUT/$1/readings.txt"
}
# check_hires NAME FIRST LAST: the first and last readings, and every axis
# never going down in between.
check_hires() {
    local first last
    first=$(head -1 "$OUT/$1/readings.txt")
    last=$(tail -1 "$OUT/$1/readings.txt")
    [ "$first" = "$2" ] && pass "$1: top left reads $2" || fail "$1" "top left: '$first', not '$2'"
    [ "$last" = "$3" ] && pass "$1: bottom right reads $3" || fail "$1" "bottom right: '$last', not '$3'"
    if python3 - "$OUT/$1/readings.txt" <<'PY'
import sys
rows = [list(map(int, l.split())) for l in open(sys.argv[1])]
sys.exit(0 if len(rows) > 20 and all(b[k] >= a[k] for a, b in zip(rows, rows[1:]) for k in range(4)) else 1)
PY
    then
        pass "$1: the readings follow the pointer across"
    else
        fail "$1" "readings went down (see out/$1/readings.txt)"
    fi
}
hires hires ""
check_log hires "port 0 = Hi-Res Mouse" "Hi-Res Mouse plugged into the right port"
# The default timing is HIRESMS's: X 0-616, Y 0-182 across the screen.
check_hires hires "19 0 0 0" "472 639 182 616"
# OS-9's timing instead: 0-639 on both axes.
hires hires_timed "hires_mouse_x=1133,5423 hires_mouse_y=1133,5423"
check_hires hires_timed "0 0 0 60" "639 639 182 572"
# The buttons: the mouse's left is the CoCo's button 1 ($FF00 bit 0), its
# right the CoCo 3's second button (bit 2).
run hires_buttons 60 "$OUT/hiresroms" "joy_right=hjoy0" '100 mouse 0 0 0\n130 peek HIRS 10\n131 mouse 0 0 1\n160 peek HIRS 10\n161 mouse 0 0 2\n190 peek HIRS 10\n191 mouse 0 0 4\n220 peek HIRS 10\n221 quit\n'
buttons=$(grep "peek HIRS" "$OUT/hires_buttons/log.txt" | awk '{print $NF}' | tr '\n' ' ')
[ "$buttons" = "00 01 04 00 " ] && pass "hires_buttons: none, left = button 1, right = button 2, middle = none" \
    || fail "hires_buttons" "buttons read '$buttons', not '00 01 04 00 '"

echo "DriveWire drives"
# Menu, down three to DriveWire, down one to Drive 0, the disks folder, the
# image: it is drive 0 of the built-in server, kept in bmcoco.cfg.
mkdir -p "$OUT/dwmenu/disks"
head -c 161280 /dev/zero > "$OUT/dwmenu/disks/nitros9.dsk"
run dwmenu 60 "$TESTROMS" "" '120 key 0x45 1\n121 key 0x45 0\n130 key 0x51 1\n131 key 0x51 0\n132 key 0x51 1\n133 key 0x51 0\n134 key 0x51 1\n135 key 0x51 0\n140 key 0x28 1\n141 key 0x28 0\n150 key 0x51 1\n151 key 0x51 0\n160 key 0x28 1\n161 key 0x28 0\n170 key 0x28 1\n171 key 0x28 0\n180 key 0x28 1\n181 key 0x28 0\n300 quit\n'
if grep -q "^dw0=.*disks/nitros9.dsk" "$OUT/dwmenu/bmcoco.cfg" 2>/dev/null; then
    pass "dwmenu: the image is DriveWire drive 0, saved to bmcoco.cfg"
else
    fail dwmenu "dw0 not in bmcoco.cfg"
fi

echo "USB sticks"
# A stick (the folder usb/) with a disk image, and DriveWire drive 0 on it
# and drive 1 on the card, from bmcoco.cfg. Menu, Run a Program, up to
# <Drives>, down to USB:, the image (a.dsk, first): it is loaded from the stick. Pulling
# the stick out ejects it and DriveWire drive 0, not drive 1.
mkdir -p "$OUT/usb/usb" "$OUT/usb/disks"
head -c 161280 /dev/zero > "$OUT/usb/usb/a.dsk"
head -c 161280 /dev/zero > "$OUT/usb/usb/dw.dsk"
head -c 161280 /dev/zero > "$OUT/usb/disks/sd.dsk"
printf 'dw0=usb/dw.dsk\ndw1=disks/sd.dsk\n' > "$OUT/usb/bmcoco.cfg"
BMCOCO_USB=1 run usb 60 "$TESTROMS" "" '120 key 0x45 1\n121 key 0x45 0\n140 key 0x28 1\n141 key 0x28 0\n160 key 0x52 1\n161 key 0x52 0\n180 key 0x28 1\n181 key 0x28 0\n200 key 0x51 1\n201 key 0x51 0\n220 key 0x28 1\n221 key 0x28 0\n240 shot stick.ppm\n241 key 0x28 1\n242 key 0x28 0\n400 usb 1 0\n500 quit\n'
check_log usb "usb/a.dsk: reading" "the image is loaded from the stick"
check_log usb "USB stick usb/ removed: 2 ejected" "the disk from the stick and DriveWire drive 0 ejected, drive 1 kept"
if grep -q "^dw0=usb/dw.dsk" "$OUT/usb/bmcoco.cfg"; then
    pass "usb: bmcoco.cfg keeps the stick's image for the next boot"
else
    fail usb "dw0 was taken out of bmcoco.cfg"
fi

echo "Wi-Fi settings keep the key"
# wpa_supplicant.conf with a key worked out from the password (64 hex
# digits, not in quotes), then one with a password that has a " in it.
# Menu (F12), Network (13 down), Wi-Fi Country (four down), Return twice:
# the country is saved again, and the key must be written back as it was.
wifi_keys() {
    local f=120 k script="" keys="0x45"
    for k in 1 2 3 4 5 6 7 8 9 10 11 12 13; do keys="$keys 0x51"; done
    keys="$keys 0x28 0x51 0x51 0x51 0x51 0x28 0x28"
    for k in $(echo $keys); do
        script="$script$f key $k 1\n$((f + 1)) key $k 0\n"
        f=$((f + 10))
    done
    printf '%s' "${script}${f} quit\n"
}
HEXKEY=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef
mkdir -p "$OUT/wifihex" "$OUT/wifiquote"
printf '# original\ncountry=GB\n\nnetwork={\n\tssid="home"\n\tpsk=%s\n\tkey_mgmt=WPA-PSK\n}\n' "$HEXKEY" > "$OUT/wifihex/wpa_supplicant.conf"
printf '# original\ncountry=GB\n\nnetwork={\n\tssid="home"\n\tpsk="say "hi" 123"\n\tkey_mgmt=WPA-PSK\n}\n' > "$OUT/wifiquote/wpa_supplicant.conf"
run wifihex 60 "$TESTROMS" "" "$(wifi_keys)"
run wifiquote 60 "$TESTROMS" "" "$(wifi_keys)"
for name in wifihex wifiquote; do
    if grep -q '^# original' "$OUT/$name/wpa_supplicant.conf"; then
        fail $name "wpa_supplicant.conf wasn't written again (the menu keys missed)"
    fi
done
if grep -q "^	psk=$HEXKEY\$" "$OUT/wifihex/wpa_supplicant.conf" && \
   grep -q '^country=GB' "$OUT/wifihex/wpa_supplicant.conf"; then
    pass "wifihex: a 64-digit key is written back whole, without quotes"
else
    fail wifihex "the key was changed (see out/wifihex/wpa_supplicant.conf)"
fi
if grep -q '^	psk="say "hi" 123"$' "$OUT/wifiquote/wpa_supplicant.conf"; then
    pass "wifiquote: a password with a \" in it is written back whole"
else
    fail wifiquote "the password was changed (see out/wifiquote/wpa_supplicant.conf)"
fi

echo "Time zones a half hour off"
# Menu (F12), Network (13 down), Time Zone (seven down), then eight down
# from UTC: UTC+5:30 (India) is saved as 330 minutes.
tz_keys() {
    local f=120 k script="" keys="0x45"
    for k in 1 2 3 4 5 6 7 8 9 10 11 12 13; do keys="$keys 0x51"; done
    keys="$keys 0x28 0x51 0x51 0x51 0x51 0x51 0x51 0x51 0x28"
    for k in 1 2 3 4 5 6 7 8; do keys="$keys 0x51"; done
    keys="$keys 0x28"
    for k in $(echo $keys); do
        script="$script$f key $k 1\n$((f + 1)) key $k 0\n"
        f=$((f + 10))
    done
    printf '%s' "${script}${f} quit\n"
}
mkdir -p "$OUT/timezone"
run timezone 60 "$TESTROMS" "" "$(tz_keys)"
if tr -d '\r' < "$OUT/timezone/bmcoco.cfg" 2>/dev/null | grep -q "^timezone=330\$"; then
    pass "timezone: UTC+5:30 is saved as 330 minutes"
else
    fail timezone "bmcoco.cfg has $(grep '^timezone' "$OUT/timezone/bmcoco.cfg" 2>/dev/null || echo 'no timezone')"
fi

echo "Screen captures"
# F9, Print Screen and the web UI: numbered files named after the disk in
# drive 0, going on from the highest number there, the picture as shown but
# without the notice of the one before.
mkdir -p "$OUT/capture/screencaptures"
head -c 161280 /dev/zero > "$OUT/capture/My Game (1983).dsk"
touch "$OUT/capture/screencaptures/000007-old.png"
run capture 60 "$TESTROMS" "" '100 webui disk 0 My Game (1983).dsk\n200 shot shown.ppm\n201 key 0x42 1\n202 key 0x42 0\n210 key 0x46 1\n211 key 0x46 0\n215 shot notice.ppm\n220 webui capture\n300 quit\n'
for n in 000008 000009 000010; do
    if size=$(python3 "$HERE/check_png.py" "$OUT/capture/screencaptures/$n-my-game-1983.png" "$OUT/capture/shown.ppm"); then
        pass "capture: $n-my-game-1983.png is the picture ($size)"
    else
        fail capture "$size"
    fi
done
differ capture shown notice
check_log capture "capture 000010-my-game-1983.png" "the web UI is told the file's name"
# Turned on its side, the capture is still upright; and with a menu open,
# a web UI capture closes it and shows the machine's screen.
run captureturn 60 "$TESTROMS" "rotate=90" '200 key 0x42 1\n201 key 0x42 0\n300 quit\n'
capture=$(ls "$OUT/captureturn/screencaptures" 2>/dev/null)
if size=$(python3 "$HERE/check_png.py" "$OUT/captureturn/screencaptures/$capture" "$OUT/capture/shown.ppm"); then
    pass "captureturn: $capture is upright ($size)"
else
    fail captureturn "$size"
fi
run capturemenu 60 "$TESTROMS" "" '120 key 0x45 1\n121 key 0x45 0\n150 webui capture\n250 quit\n'
capture=$(ls "$OUT/capturemenu/screencaptures" 2>/dev/null)
if size=$(python3 "$HERE/check_png.py" "$OUT/capturemenu/screencaptures/$capture" "$OUT/capture/shown.ppm"); then
    pass "capturemenu: the menu closed for the capture"
else
    fail capturemenu "$size"
fi

echo "The web UI's media requests"
mkdir -p "$OUT/media"
head -c 161280 /dev/zero > "$OUT/media/one.dsk"
head -c 161280 /dev/zero > "$OUT/media/two.dsk"
head -c 512 /dev/zero > "$OUT/media/tape.cas"
# In, then a disk and the tape out; five at once are one too many; and
# with Drive 0's menu page open (Down, Enter, Enter), which stays open.
run media 60 "$TESTROMS" "" '100 webui disk 0 one.dsk\n101 webui disk 3 two.dsk\n102 webui tape tape.cas\n105 webui media\n120 webui eject disk 3\n121 webui eject tape\n125 webui media\n130 webui disk 1 none.dsk\n131 webui media\n140 webui eject disk 1\n140 webui eject disk 1\n140 webui eject disk 1\n140 webui eject disk 1\n140 webui eject disk 2\n150 key 0x45 1\n151 key 0x45 0\n160 key 0x51 1\n161 key 0x51 0\n170 key 0x28 1\n171 key 0x28 0\n180 key 0x28 1\n181 key 0x28 0\n200 shot page.ppm\n201 webui eject disk 0\n203 webui media\n210 key 0x51 1\n211 key 0x51 0\n220 shot ejected.ppm\n230 quit\n'
check_log media "media 0=\[[^]]*one.dsk\] 1=\[\] 2=\[\] 3=\[[^]]*two.dsk\] .*tape=\[[^]]*tape.cas\]" "disks and a tape go in"
check_log media "frame 12[0-9]: media 0=\[[^]]*one.dsk\] 1=\[\] 2=\[\] 3=\[\] .*tape=\[\]" "and come out"
check_log media "frame 13[0-9]: media 0=\[[^]]*one.dsk\] 1=\[\]" "a file that isn't there leaves the drive empty"
check_log media "refused: webui eject disk 2" "a full queue refuses"
check_log media "frame 20[0-9]: media 0=\[\]" "a disk comes out while a menu is open"
differ media page ejected

echo "The Network page's clock"
# Menu, Network, down to Sync Time Now (eight down), a screenshot, Enter, a
# screenshot: the clock line shows "(syncing)" and is drawn again by itself.
clock_keys() {
    local f=120 k script="" keys="0x45"
    for k in 1 2 3 4 5 6 7 8 9 10 11 12 13; do keys="$keys 0x51"; done
    keys="$keys 0x28"
    for k in 1 2 3 4 5 6 7 8; do keys="$keys 0x51"; done
    for k in $(echo $keys); do
        script="$script$f key $k 1\n$((f + 1)) key $k 0\n"
        f=$((f + 10))
    done
    printf '%s' "${script}$((f + 20)) shot before.ppm\n$((f + 21)) key 0x28 1\n$((f + 22)) key 0x28 0\n$((f + 50)) shot after.ppm\n$((f + 60)) quit\n"
}
BMCOCO_IP=192.168.1.50 run clock 60 "$TESTROMS" "network=wifi" "$(clock_keys)"
differ clock before after

echo "Swapping joystick ports"
# Joystick 2 in the right port, none in the left (as XRoar keeps it, the
# right holding the left's usual joystick). Menu, Joysticks (J), Swap Ports:
# both ports are saved, the empty one as "none".
mkdir -p "$OUT/joyswap"
printf 'joy_right=joy1\njoy_left=none\n' > "$OUT/joyswap/bmcoco.cfg"
run joyswap 60 "$TESTROMS" "" '120 key 0x45 1\n121 key 0x45 0\n140 type j\n160 key 0x28 1\n161 key 0x28 0\n180 key 0x51 1\n181 key 0x51 0\n200 key 0x51 1\n201 key 0x51 0\n220 key 0x28 1\n221 key 0x28 0\n300 quit\n'
if grep -q "^joy_right=none" "$OUT/joyswap/bmcoco.cfg" && grep -q "^joy_left=joy1" "$OUT/joyswap/bmcoco.cfg"; then
    pass "joyswap: the empty port is saved as none, the other as joy1"
else
    fail joyswap "bmcoco.cfg has $(grep '^joy_' "$OUT/joyswap/bmcoco.cfg" | tr '\n' ' ')"
fi

echo "Missing ROMs are named by their files"
run cp400 60 "$TESTROMS" "machine=cp400" '100 quit\n'
check_log cp400 "ROMs not found: cp400bas.rom, cp400extbas.rom" "a CP-400 without its ROMs names them"

echo "Hard disk and DriveWire images"
mkdir -p "$OUT/imgfile"
if (cd "$OUT/imgfile" && "$HERE/build/imgfile_test" > log.txt 2>&1); then
    grep "^PASS" "$OUT/imgfile/log.txt"
else
    grep "^FAIL" "$OUT/imgfile/log.txt"
    fail imgfile "see out/imgfile/log.txt"
fi

echo "Hard disks"
# A card with a stand-in HDB-DOS ROM and a blank hard disk image. Menu,
# Hard Disks (down two), Drive 0, the disks folder, the image: the IDE
# interface is plugged in with it, and both come back at the next boot.
mkdir -p "$OUT/hd/disks" "$OUT/hdroms"
cp "$TESTROMS"/* "$OUT/hdroms/"
head -c 16384 /dev/zero > "$OUT/hdroms/hdblba.rom"
head -c 1048576 /dev/zero > "$OUT/hd/disks/test.ide"
run hd 60 "$OUT/hdroms" "" '120 key 0x45 1\n121 key 0x45 0\n130 key 0x51 1\n131 key 0x51 0\n132 key 0x51 1\n133 key 0x51 0\n140 key 0x28 1\n141 key 0x28 0\n160 key 0x28 1\n161 key 0x28 0\n170 key 0x28 1\n171 key 0x28 0\n180 key 0x28 1\n181 key 0x28 0\n300 quit\n'
check_log hd "Glenside \| IDE interface" "the IDE interface is plugged in"
check_log hd "FILE hdblba.rom" "with HDB-DOS"
if grep -q "^hd0=.*disks/test.ide" "$OUT/hd/bmcoco.cfg" 2>/dev/null && grep -q "^hd_cart=ide" "$OUT/hd/bmcoco.cfg"; then
    pass "hd: the image and the interface saved to bmcoco.cfg"
else
    fail hd "hd0 / hd_cart not in bmcoco.cfg"
fi
(cd "$OUT/hd" && printf '100 quit\n' | BMCOCO_REFRESH=60 BMCOCO_CMDLINE="root=." "$SIM" > log2.txt 2>&1)
if grep -q "IDE interface" "$OUT/hd/log2.txt" && grep -q "test.ide" "$OUT/hd/log2.txt"; then
    pass "hd: the next boot has them again"
else
    fail hd "the next boot didn't have the hard disk (see out/hd/log2.txt)"
fi

if [ -n "${BMCOCO_ROMS:-}" ]; then
    echo "Color BASIC (real ROMs from $BMCOCO_ROMS)"
    run basic 60 "$BMCOCO_ROMS" "" '200 shot boot.ppm\n210 type PRINT "HELLO"\\n\n400 shot hello.ppm\n401 type SOUND 100,30\\n\n600 audio\n601 quit\n'
    check_log basic "Slot +[0-9]: Colour BASIC" "Color BASIC ROM found"
    check_log basic "Disk Extended Colour BASIC" "Disk BASIC ROM found"
    differ basic boot hello
    check_audio basic

    echo "CoCo 3 (real ROM)"
    run coco3 60 "$BMCOCO_ROMS" "machine=coco3" '300 shot boot.ppm\n301 quit\n'
    check_log coco3 "Super Extended Colour BASIC" "CoCo 3 ROM found"
    check_log coco3 "synchronised to the display" "CoCo 3 locked to 60 Hz"

    echo "CoCo 3: the bit-banger's input and the gamepad's X"
    # The program puts at 16000 a marker, the serial input (PEEK(65314)
    # AND 1: 1 is mark, a quiet line), then waits for the right joystick's
    # fire or a key and stores the fire bit (0 pressed) and whether a key
    # came. X fires and types nothing; with pad_keys=1 it types Space.
    # One line every 250 frames: longer typed lines get cut off.
    padx_script() {
        local f=150 l s=""
        for l in 'POKE 16000,66' 'POKE 16001,77' 'POKE 16002,81' 'POKE 16003,90' \
                 'POKE 16004,PEEK(65314) AND 1' '10 F=PEEK(65280) AND 1' '20 K$=INKEY$' \
                 '30 IF F=1 AND LEN(K$)=0 THEN 10' '40 POKE 16005,F' '50 POKE 16006,LEN(K$)' \
                 '60 GOTO 60' 'RUN'; do
            s="$s$f type $l\\\\n\n"
            f=$((f + 250))
        done
        echo "$s$((f + 60)) pad 0 0x4\n$((f + 90)) pad 0 0\n$((f + 150)) peek BMQZ 3\n$((f + 151)) quit\n"
    }
    run padx 60 "$BMCOCO_ROMS" "machine=coco3" "$(padx_script)"
    run padkeys 60 "$BMCOCO_ROMS" "machine=coco3 pad_keys=1" "$(padx_script)"
    if grep -q "peek BMQZ: 01 00 00" "$OUT/padx/log.txt"; then
        pass "padx: the serial input idles at 1; X fires, typing nothing"
    else
        fail padx "expected 01 00 00 (see out/padx/log.txt)"
    fi
    if grep -q "peek BMQZ: 01 01 01" "$OUT/padkeys/log.txt"; then
        pass "padkeys: with pad_keys=1, X types a key and doesn't fire"
    else
        fail padkeys "expected 01 01 01 (see out/padkeys/log.txt)"
    fi

    echo "The keypad"
    # The keypad's 5 types a 5 (typed keys would pass on a symbol that
    # isn't a character, and nothing would be typed).
    # Compared with a run without it (the cursor blinks).
    run keypad 60 "$BMCOCO_ROMS" "" '210 key 0x5d 1\n216 key 0x5d 0\n260 shot after.ppm\n261 quit\n'
    run keypad_none 60 "$BMCOCO_ROMS" "" '260 shot after.ppm\n261 quit\n'
    if [ -f "$OUT/keypad/after.ppm" ] && [ -f "$OUT/keypad_none/after.ppm" ] \
       && ! screens_equal "$OUT/keypad/after.ppm" "$OUT/keypad_none/after.ppm"; then
        pass "keypad: the keypad's 5 types"
    else
        fail keypad "the keypad's 5 typed nothing (see out/keypad)"
    fi

    echo "A 4K CoCo 1, and each machine's ROMs and cartridge"
    # Below 16K, Color BASIC alone (1.2: 1.3 doesn't start in 4K), as on
    # a real 4K CoCo: XRoar on its own loads Extended and Disk BASIC too,
    # and hangs.
    run coco4k 60 "$BMCOCO_ROMS" "machine=cocous ram_cocous=4" '300 peek COLO 4\n301 quit\n'
    if grep -q "FILE bas12.rom" "$OUT/coco4k/log.txt" && ! grep -q "FILE extbas\|FILE disk" "$OUT/coco4k/log.txt"; then
        pass "coco4k: Color BASIC 1.2 only (no Extended or Disk BASIC)"
    else
        fail coco4k "expected bas12.rom alone (see out/coco4k/log.txt)"
    fi
    # The banner, COLOR BASIC 1.2, in screen memory ("R BA" after COLO; a space is $60 on the screen).
    if grep -q "peek COLO: 52 60 42 41" "$OUT/coco4k/log.txt"; then
        pass "coco4k: BASIC starts (its banner is on the screen)"
    else
        fail coco4k "no COLOR BASIC banner on the screen (see out/coco4k/log.txt)"
    fi
    # The menu's choices, kept in bmcoco.cfg: no cartridge, Color BASIC 1.0.
    mkdir -p "$OUT/cocoroms"
    printf 'ram_cocous=16\ncart_cocous=none\nbas_cocous=bas10\n' > "$OUT/cocoroms/bmcoco.cfg"
    run cocoroms 60 "$BMCOCO_ROMS" "machine=cocous" '300 quit\n'
    if grep -q "FILE bas10.rom" "$OUT/cocoroms/log.txt" && grep -q "FILE extbas" "$OUT/cocoroms/log.txt" \
       && ! grep -q "FILE disk" "$OUT/cocoroms/log.txt"; then
        pass "cocoroms: bas_ and cart_ in bmcoco.cfg: Color BASIC 1.0, Extended BASIC, no cartridge"
    else
        fail cocoroms "expected bas10 and extbas, no disk ROM (see out/cocoroms/log.txt)"
    fi

    echo "CoCo 3 sound on a 60 Hz display"
    # A CoCo 3 (59.69 Hz) locked to 60 Hz runs 0.5% fast: the sound must be
    # slowed to fit, never cut off with the buffer full (which clicks), and
    # PLAY's notes stay in tune (F 349 Hz, E 330 Hz).
    run coco3play 60 "$BMCOCO_ROMS" "machine=coco3" '300 type PLAY"FEFEFE"\\n\n900 audio\n901 quit\n'
    line=$(grep "audio written" "$OUT/coco3play/log.txt" | tail -1)
    max=$(echo "$line" | sed 's/.*after write max \([0-9]*\).*/\1/')
    cap=$(grep "sound open" "$OUT/coco3play/log.txt" | head -1 | sed 's/.*, \([0-9]*\) frames.*/\1/')
    # (with the old one-sample corrections it reached 2645 of 2646)
    if [ -n "$max" ] && [ -n "$cap" ] && [ "$max" -le $((cap * 97 / 100)) ]; then
        pass "coco3play: the sound buffer never fills ($max of $cap)"
    else
        fail coco3play "the sound buffer filled: $line (capacity $cap)"
    fi
    check_audio coco3play

    echo "CoCo 3 sound at 48 kHz (the Pi 4 and 5's HDMI)"
    # The sound must be made at the output's rate: made at 44100 Hz and
    # played at 48000 it ran dry all the time, stretched by 9% (+3900 a
    # second) in jumps. Locked 0.5% fast it should need about -240 (after
    # the first second, which fills the buffer).
    BMCOCO_SIM_RATE=48000 run coco3play48 60 "$BMCOCO_ROMS" "machine=coco3" '300 type PLAY"FEFEFE"\\n\n900 audio\n901 quit\n'
    worst=$(grep "sound rate corrections" "$OUT/coco3play48/log.txt" | tail -n +2 | sed 's/.*corrections [+-]*\([0-9]*\).*/\1/' | sort -n | tail -1)
    if [ "${worst:-0}" -le 1000 ]; then
        pass "coco3play48: the sound made at 48 kHz (corrections at most ${worst:-0} a second)"
    else
        fail coco3play48 "sound rate corrections of $worst a second: not made at the output's rate"
    fi
    check_audio coco3play48

    echo "Disk activity"
    # DOS on a blank disk reads track 34: the light, drive, track, side and
    # sector at the bottom left. On a disk whose sectors are numbered from
    # 2, sector 1 isn't found (DOS retries for ever): that is shown in red.
    mkdir -p "$OUT/disk_ok" "$OUT/disk_rnf"
    python3 -c "open('$OUT/disk_ok/blank.dsk','wb').write(b'\\xff'*35*18*256)"
    python3 -c "open('$OUT/disk_rnf/off.dsk','wb').write(bytes([18,1,1,2])+b'\\xff'*35*18*256)"
    run disk_ok 60 "$BMCOCO_ROMS" "" '200 run blank.dsk\n330 shot busy.ppm\n800 shot idle.ppm\n801 quit\n'
    run disk_rnf 60 "$BMCOCO_ROMS" "" '200 run off.dsk\n900 shot rnf.ppm\n901 quit\n'
    # disk_colours FILE: red and bright green pixels at the bottom left
    disk_colours() {
        python3 - "$1" <<'PYEOF'
import sys
data = open(sys.argv[1], 'rb').read()
parts = data.split(b'\n', 3)
w, h = map(int, parts[1].split())
px = parts[3]
red = green = 0
for y in range(h - 40, h):
    for x in range(0, 420):
        r, g, b = px[(y * w + x) * 3:(y * w + x) * 3 + 3]
        if r > 200 and g < 60 and b < 60: red += 1
        if g > 230 and r < 60 and b < 60: green += 1
print(red, green)
PYEOF
    }
    read red green <<< "$(disk_colours "$OUT/disk_ok/busy.ppm")"
    if [ "$red" -gt 0 ] && [ "$red" -lt 400 ] && [ "$green" -gt 200 ]; then
        pass "disk_ok: the light and the drive's track and sector while loading"
    else
        fail disk_ok "no disk activity shown (red $red, green $green; see out/disk_ok/busy.ppm)"
    fi
    read red green <<< "$(disk_colours "$OUT/disk_ok/idle.ppm")"
    if [ "$red" -eq 0 ] && [ "$green" -eq 0 ]; then
        pass "disk_ok: gone when the disk is idle"
    else
        fail disk_ok "still shown when idle (see out/disk_ok/idle.ppm)"
    fi
    read red green <<< "$(disk_colours "$OUT/disk_rnf/rnf.ppm")"
    if [ "$red" -gt 1000 ]; then
        pass "disk_rnf: a sector not found shown in red"
    else
        fail disk_rnf "no error shown (red $red; see out/disk_rnf/rnf.ppm)"
    fi

    echo "Changed floppy disks saved"
    # DSKO$ writes track 1's sector 1 once: the image has it a few seconds
    # later, with no eject. Then writes all the time, for 20 s: the image is
    # saved every ten seconds, not every two or three.
    mkdir -p "$OUT/disk_save" "$OUT/disk_busy"
    for t in disk_save disk_busy; do
        python3 -c "open('$OUT/$t/blank.dsk','wb').write(b'\\xff'*35*18*256)"
        printf 'machine coco2bus\n' > "$OUT/$t/xroar.conf"
    done
    run disk_save 60 "$BMCOCO_ROMS" "" '100 webui disk 0 blank.dsk\n300 type 10 CLEAR 600:A$=STRING$(128,65)\\n\n500 type 20 DSKO$ 0,1,1,A$,A$\\n\n700 type RUN\\n\n1100 quit\n'
    run disk_busy 60 "$BMCOCO_ROMS" "" '100 webui disk 0 blank.dsk\n300 type 10 CLEAR 600:A$=STRING$(128,65)\\n\n500 type 20 DSKO$ 0,1,1,A$,A$:GOTO 20\\n\n700 type RUN\\n\n2100 quit\n'
    for t in disk_save disk_busy; do
        if python3 -c "import sys; d = open(sys.argv[1], 'rb').read(); sys.exit(0 if d == b'\\xff' * 4608 + b'A' * 256 + b'\\xff' * (161280 - 4864) else 1)" "$OUT/$t/blank.dsk"; then
            pass "$t: the sector is in the image, the rest unchanged"
        else
            fail "$t" "the image isn't as written (see out/$t/log.txt)"
        fi
    done
    saves=$(grep -c "Floppy disks: changes written" "$OUT/disk_save/log.txt")
    [ "$saves" -eq 1 ] && pass "disk_save: saved once" || fail disk_save "saved $saves times"
    saves=$(grep -c "Floppy disks: changes written" "$OUT/disk_busy/log.txt")
    if [ "$saves" -ge 1 ] && [ "$saves" -le 2 ]; then
        pass "disk_busy: saved every ten seconds while busy ($saves in 23 s)"
    else
        fail disk_busy "saved $saves times in 23 s"
    fi

    echo "Hard disk and DriveWire activity"
    # A stand-in HDB-DOS (make_activity_test.py), which Extended BASIC runs
    # as it boots, reads IDE drive 0 sector 7, then a sector past the end of
    # the image, then DriveWire drive 0 sector 5 (the built-in server), then
    # empty DriveWire drive 3, a second and a half apart: each is shown in
    # turn, the light on while it's read, the errors in red.
    mkdir -p "$OUT/activity/roms" "$OUT/activity/disks"
    for f in "$BMCOCO_ROMS"/*; do ln -s "$f" "$OUT/activity/roms/" 2>/dev/null; done
    rm -f "$OUT/activity/roms/hdblba.rom"   # a link to the ROM folder's, if it has one
    python3 "$HERE/make_activity_test.py" "$OUT/activity/roms" > /dev/null || exit 1
    head -c 1048576 /dev/zero > "$OUT/activity/disks/hd.vhd"
    head -c 161280 /dev/zero > "$OUT/activity/disks/dw.dsk"
    printf 'hd0=disks/hd.vhd\nhd_cart=ide\ndw0=disks/dw.dsk\n' > "$OUT/activity/bmcoco.cfg"
    run activity 60 "$OUT/activity/roms" "machine=coco2bus" '100 shot hd.ppm\n160 shot hd_off.ppm\n240 shot hd_error.ppm\n320 shot dw.ppm\n440 shot dw_error.ppm\n650 shot idle.ppm\n651 quit\n'
    # activity_shown NAME FILE RED_MIN RED_MAX GREEN_MIN GREEN_MAX MESSAGE
    activity_shown() {
        read red green <<< "$(disk_colours "$OUT/$1/$2.ppm")"
        if [ "$red" -ge "$3" ] && [ "$red" -le "$4" ] && [ "$green" -ge "$5" ] && [ "$green" -le "$6" ]; then
            pass "$1: $7"
        else
            fail "$1" "$7: red $red, green $green (see out/$1/$2.ppm)"
        fi
    }
    activity_shown activity hd 1 400 200 100000 "the light and HD0's sector while it's read"
    activity_shown activity hd_off 0 0 200 100000 "the sector stays shown, the light off"
    activity_shown activity hd_error 500 100000 0 0 "a sector past the end in red"
    activity_shown activity dw 1 400 200 100000 "the light and DriveWire drive 0's sector"
    activity_shown activity dw_error 500 100000 0 0 "DriveWire's empty drive in red"
    activity_shown activity idle 0 0 0 0 "gone once all is quiet"

    echo "Hard disks when BMCoco picks the machine"
    # With no machine= BMCoco switches to the first CoCo it has ROMs for,
    # which comes with RS-DOS: the IDE interface chosen for the hard disks
    # must go back in, with its image (the stand-in HDB-DOS reads it).
    mkdir -p "$OUT/hdpick"
    ln -s "$OUT/activity/disks" "$OUT/hdpick/disks"
    cp "$OUT/activity/bmcoco.cfg" "$OUT/hdpick/bmcoco.cfg"
    run hdpick 60 "$OUT/activity/roms" "" '100 shot hd.ppm\n101 quit\n'
    if [ "$(grep '^\[part:' "$OUT/hdpick/log.txt" | grep -v 'part:coco' | tail -1)" = "[part:ide] Glenside | IDE interface" ]; then
        pass "hdpick: the IDE interface is plugged in after the machine is chosen"
    else
        fail hdpick "the IDE interface didn't come back (see out/hdpick/log.txt)"
    fi
    activity_shown hdpick hd 1 400 200 100000 "its hard disk is there (read by the stand-in HDB-DOS)"

    echo "Becker port (real ROMs, a stand-in DriveWire server)"
    # On the Pi the C library's socket calls hold its open files' lock while
    # they wait: a connect() in the background then hung the Pi as soon as
    # the emulator opened a file. The port must use host_tcp_* instead.
    if grep -nE '(^|[^_a-zA-Z])(connect|recv|send|socket|accept|bind|listen|gethostbyname|getaddrinfo)\(' "$HERE/../../src/port/"*.c > /dev/null; then
        fail sockets "src/port calls the C library's sockets (use host_tcp_*)"
    else
        pass "sockets: the port uses host_tcp_*, not the C library's sockets"
    fi
    # The IDE interface (a stand-in HDB-DOS: only its Becker port is used)
    # in xroar.conf. A BASIC program writes A to the port's data register,
    # waits for the server's answer (Z) and writes it back.
    # becker NAME CONNECT_FRAMES: connecting takes that many frames (as it
    # can on the Pi); the CoCo goes on meanwhile, the port reading empty.
    becker() {
        local name=$1 frames=$2 server
        mkdir -p "$OUT/$name/roms"
        for f in "$BMCOCO_ROMS"/*; do ln -s "$f" "$OUT/$name/roms/" 2>/dev/null; done
        rm -f "$OUT/$name/roms/hdblba.rom"   # a link to the ROM folder's, if it has one
        head -c 8192 /dev/zero > "$OUT/$name/roms/hdblba.rom"
        printf 'machine coco2bus\nmachine-cart ide\n' > "$OUT/$name/xroar.conf"
        python3 - "$OUT/$name/server.log" <<'EOF' &
import socket, sys
log = open(sys.argv[1], 'w')
s = socket.socket()
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(('127.0.0.1', 65511))
s.listen(1)
s.settimeout(30)
c, _ = s.accept()
c.settimeout(30)
data = c.recv(16)
log.write('got %s\n' % list(data))
log.flush()
c.sendall(b'Z')
data = c.recv(16)
log.write('got back %s\n' % list(data))
log.flush()
data = c.recv(16)
log.write('closed\n' if data == b'' else 'more %s\n' % list(data))
log.flush()
EOF
        server=$!
        sleep 1
        (cd "$OUT/$name" && printf '%s\n' '300 type 10 POKE &HFF42,65\n' '500 type 20 IF PEEK(&HFF41)=0 THEN 20\n' \
            '800 type 30 POKE &HFF42,PEEK(&HFF42)\n' '1100 type RUN\n' '1999 audio' '2000 shot result.ppm' \
            '2001 webui reboot' '2100 quit' | \
            BMCOCO_REFRESH=60 BMCOCO_IP=127.0.0.1 BMCOCO_SIM_CONNECT_FRAMES=$frames \
            BMCOCO_CMDLINE="root=. becker_ip=127.0.0.1 becker_port=65511" "$SIM" > log.txt 2>&1)
        wait $server 2>/dev/null
        check_log $name "Becker port: connected to DriveWire server 127.0.0.1:65511" "connects to the server"
        if grep -q "got \[65\]" "$OUT/$name/server.log" 2>/dev/null; then
            pass "$name: the server got what BASIC wrote"
        else
            fail $name "the server didn't get A (see out/$name/server.log)"
        fi
        if grep -q "got back \[90\]" "$OUT/$name/server.log" 2>/dev/null; then
            pass "$name: BASIC read the server's answer"
        else
            fail $name "BASIC didn't read Z (see out/$name/server.log)"
        fi
        # The web UI's Reboot closed the connection first (on the Pi a
        # reboot alone would leave the server holding it).
        check_log $name "reboot requested at frame [0-9]*, 0 connection" "the connection is closed before the reboot"
        # While BASIC waited for Z, the port let the network run between
        # frames (every 0.5 ms), and the CoCo kept every frame.
        yields=$(grep "yields between frames" "$OUT/$name/log.txt" | sed 's/.*\] \([0-9]*\) yields.*/\1/')
        if [ "${yields:-0}" -gt 0 ]; then
            pass "$name: the network polled while waiting for the reply ($yields times)"
        else
            fail $name "no polling while waiting for the reply"
        fi
        line=$(grep "frames presented" "$OUT/$name/log.txt" | tail -1)
        presented=$(echo "$line" | sed 's/.*: \([0-9]*\) frames presented/\1/')
        if [ "${presented:-0}" -ge 1999 ]; then
            pass "$name: no dropped frames ($presented/1999)"
        else
            fail $name "frames presented: $line"
        fi
    }
    echo "FujiNet as the DriveWire server (a stand-in FujiNet)"
    # A stand-in HDB-DOS (make_fujinet_test.py) asks the server, through the
    # IDE interface's Becker port, FujiNet's DEVICE_READY, then a FujiNet
    # command whose bytes look like DriveWire's READ (answered $F6, which as
    # READ's error is "no disk"), then reads sector 7 with READEX. FujiNet's
    # own commands don't give their length: the activity light must let
    # them go by, and show DW0 LSN 7 without an error.
    mkdir -p "$OUT/fujinet/roms"
    for f in "$BMCOCO_ROMS"/*; do ln -s "$f" "$OUT/fujinet/roms/" 2>/dev/null; done
    rm -f "$OUT/fujinet/roms/hdblba.rom"   # a link to the ROM folder's, if it has one
    python3 "$HERE/make_fujinet_test.py" "$OUT/fujinet/roms" --lsn 7 > /dev/null || exit 1
    printf 'machine coco2bus\nmachine-cart ide\n' > "$OUT/fujinet/xroar.conf"
    python3 - "$OUT/fujinet/server.log" <<'EOF' &
import socket, sys
log = open(sys.argv[1], 'w')
s = socket.socket()
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(('127.0.0.1', 65512))
s.listen(1)
s.settimeout(30)
c, _ = s.accept()
c.settimeout(30)
def get(n):
    data = b''
    while len(data) < n:
        more = c.recv(n - len(data))
        if not more:
            raise EOFError
        data += more
    return data
try:
    while True:
        op = get(1)[0]
        if op == 0xE2:
            cmd = get(1)[0]
            if cmd == 0x00:
                c.sendall(b'\x01')
                log.write('ready\n')
            elif cmd == 0x52:
                get(4)
                c.sendall(b'\xf6')
                log.write('fuji 52\n')
        elif op == 0xD2:
            lsn = int.from_bytes(get(4)[1:], 'big')
            sector = bytes((lsn + i) & 0xff for i in range(256))
            c.sendall(sector)
            sum_ = int.from_bytes(get(2), 'big')
            ok = sum_ == sum(sector) & 0xffff
            c.sendall(b'\x00' if ok else b'\xf3')
            log.write('readex %d %s\n' % (lsn, 'ok' if ok else 'bad checksum'))
        log.flush()
except (EOFError, OSError):
    log.write('closed\n')
EOF
    server=$!
    sleep 1
    (cd "$OUT/fujinet" && printf '220 shot dw.ppm\n221 peek FNOK 4\n222 quit\n' | \
        BMCOCO_REFRESH=60 BMCOCO_IP=127.0.0.1 \
        BMCOCO_CMDLINE="root=. machine=coco2bus webui=0 becker_ip=127.0.0.1 becker_port=65512 becker_log=1" "$SIM" > log.txt 2>&1)
    kill $server 2>/dev/null
    wait $server 2>/dev/null
    if grep -q "ready" "$OUT/fujinet/server.log" && grep -q "fuji 52" "$OUT/fujinet/server.log" \
       && grep -q "readex 7 ok" "$OUT/fujinet/server.log"; then
        pass "fujinet: FujiNet's commands and READEX reach the server"
    else
        fail fujinet "the server got $(tr '\n' ' ' < "$OUT/fujinet/server.log" 2>/dev/null) (see out/fujinet)"
    fi
    check_log fujinet "peek FNOK: 01 00 07 08" "the CoCo got READY, no error and the sector"
    activity_shown fujinet dw 0 400 200 100000 "the light shows DW0's sector, not FujiNet's bytes as an error"
    # The CoCo writes a byte at a time; each command goes out in one send
    # (on the Pi, one network packet) once it reads the port for the
    # reply: 4 for the 15 bytes (a FujiNet on Wi-Fi drops some of a flood
    # of one byte packets, and its commands broke).
    check_log fujinet "4 TCP sends, 15 bytes" "the CoCo's bytes go out a command at a time, not a byte at a time"
    # A lost packet is sent again after 300 ms at least, within FujiNet's
    # 500 ms wait for each byte (Circle's default is 1 s).
    check_log fujinet "lost packets sent again after 300 ms at least" "the connection resends lost packets sooner than Circle's 1 s"
    # becker_log=1 logs each send and reply, for finding where a server is
    # slow or out of step.
    check_log fujinet "Becker [0-9.]+ ms: sent 2: e2 00$" "becker_log: a send and its bytes"
    check_log fujinet "Becker [0-9.]+ ms: got 1 \([0-9.]+ ms after the send\): 01$" "becker_log: the reply and how long it took"
    check_log fujinet "Becker [0-9.]+ ms: got 256 .*: 07 08 09 0a 0b 0c 0d 0e \.\.\.$" "becker_log: a sector's first bytes"

    echo "The built-in DriveWire server"
    # No server address: the Becker port talks to BMCoco's own server,
    # with test.dsk in drive 0 (sector 1 all 7s). BASIC writes to virtual
    # channel 0, not open (as NitrOS-9 does: just the opcode and channel),
    # reads sector 1 (READEX), sends the checksum, then writes each byte plus one plus
    # the error it got into sector 2 (WRITE): sector 2 of the image must
    # then be all 8s.
    mkdir -p "$OUT/dw/roms" "$OUT/dw/disks"
    for f in "$BMCOCO_ROMS"/*; do ln -s "$f" "$OUT/dw/roms/" 2>/dev/null; done
    rm -f "$OUT/dw/roms/hdblba.rom"
    head -c 8192 /dev/zero > "$OUT/dw/roms/hdblba.rom"
    printf 'machine coco2bus\nmachine-cart ide\n' > "$OUT/dw/xroar.conf"
    python3 -c "import sys; sys.stdout.buffer.write(bytes(256) + bytes([7]) * 256 + bytes(256 * 33))" > "$OUT/dw/disks/test.dsk"
    printf 'dw0=disks/test.dsk\n' > "$OUT/dw/bmcoco.cfg"
    (cd "$OUT/dw" && printf '%s\n' \
        '300 type 10 DIM D(255)\n' \
        '500 type 20 FOR I=0 TO 6:READ A:POKE &HFF42,A:NEXT\n' \
        '900 type 30 S=0:FOR I=0 TO 255:D(I)=PEEK(&HFF42):S=S+D(I):NEXT\n' \
        '1400 type 40 H=INT(S/256):POKE &HFF42,H:POKE &HFF42,S-H*256:E=PEEK(&HFF42)\n' \
        '2000 type 50 FOR I=0 TO 4:READ A:POKE &HFF42,A:NEXT\n' \
        '2400 type 60 T=0:FOR I=0 TO 255:V=D(I)+1+E:POKE &HFF42,V:T=T+V:NEXT\n' \
        '2900 type 70 H=INT(T/256):POKE &HFF42,H:POKE &HFF42,T-H*256:R=PEEK(&HFF42)\n' \
        '3500 type 80 DATA 100,0,210,0,0,0,1,87,0,0,0,2\n' \
        '3900 type RUN\n' \
        '5000 quit' | \
        BMCOCO_REFRESH=60 BMCOCO_CMDLINE="root=." "$SIM" > log.txt 2>&1)
    check_log dw "Becker port: the built-in DriveWire server" "the Becker port uses the built-in server"
    if python3 -c "import sys; d = open(sys.argv[1], 'rb').read(); sys.exit(0 if d[512:768] == bytes([8]) * 256 else 1)" "$OUT/dw/disks/test.dsk"; then
        pass "dw: BASIC read a sector and wrote one through it"
    else
        fail dw "sector 2 of test.dsk isn't all 8s"
    fi

    echo "The built-in DriveWire server's virtual channels"
    # BASIC speaks DriveWire through the Becker port as NitrOS-9 does: opens
    # channel 0 (SERINIT), writes its first line (SERWRITEM), polls SERREAD
    # (fetching what's waiting with SERREADM), sends back what it got, and
    # waits for the channel to be reported closed (SERREAD 16). "tcp
    # connect" must answer OK connected and carry the server's WELCOME (the
    # call made 120 frames late, every frame shown); to a port nobody
    # listens on, FAIL 246; "ATDT" CONNECT and WELCOME; "dw disk show" the
    # drives, then closed.
    dwch_basic() {
        printf '%s\n' '300 type 5 POKE &HFF42,&H45:POKE &HFF42,0\n' \
            "500 type 10 A\$=\"$1\":GOSUB 500\\n" \
            '800 type 20 S$="":FOR K=1 TO 300:POKE &HFF42,&H43:GOSUB 600:A=R:GOSUB 600:IF A=17 THEN N=R:GOSUB 700\n' \
            '1500 type 30 IF A=1 THEN S$=S$+CHR$(R)\n' \
            '1800 type 40 IF A=16 THEN C=1:K=300\n' \
            '2100 type 50 NEXT:IF C=0 THEN A$=S$:GOSUB 500\n' \
            '2500 type 60 FOR K=1 TO 300:POKE &HFF42,&H43:GOSUB 600:A=R:GOSUB 600:IF A=16 THEN C=1:K=300\n' \
            '3200 type 70 NEXT:PRINT S$:IF C THEN PRINT "CLOSED"\n' \
            '3500 type 80 END\n' \
            '3700 type 500 POKE &HFF42,&H64:POKE &HFF42,0:POKE &HFF42,LEN(A$)+1:FOR I=1 TO LEN(A$):POKE &HFF42,ASC(MID$(A$,I,1)):NEXT\n' \
            '4600 type 510 POKE &HFF42,13:RETURN\n' \
            '4900 type 600 IF (PEEK(&HFF41) AND 2)=0 THEN 600\n' \
            '5300 type 610 R=PEEK(&HFF42):RETURN\n' \
            '5600 type 700 POKE &HFF42,&H63:POKE &HFF42,0:POKE &HFF42,N:FOR I=1 TO N:GOSUB 600:S$=S$+CHR$(R):NEXT:RETURN\n' \
            '6500 type RUN\n' '14000 shot result.ppm' '14000 audio' '14001 quit'
    }
    dwch_server() {
        python3 - "$1" "$2" <<'EOF' &
import socket, sys
log = open(sys.argv[1], 'w')
s = socket.socket()
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(('127.0.0.1', int(sys.argv[2])))
s.listen(1)
s.settimeout(120)
c, _ = s.accept()
log.write('connected\n')
log.flush()
c.sendall(b'WELCOME\r\n')
c.settimeout(120)
got = b''
while b'WELCOME' not in got:
    d = c.recv(256)
    if not d:
        break
    got += d
log.write('got back %r\n' % got)
log.flush()
c.close()
EOF
    }
    dwch_run() {
        local name=$1 command=$2
        mkdir -p "$OUT/$name/roms"
        for f in "$BMCOCO_ROMS"/*; do ln -s "$f" "$OUT/$name/roms/" 2>/dev/null; done
        rm -f "$OUT/$name/roms/hdblba.rom"
        head -c 8192 /dev/zero > "$OUT/$name/roms/hdblba.rom"
        printf 'machine coco2bus\nmachine-cart ide\n' > "$OUT/$name/xroar.conf"
        (cd "$OUT/$name" && dwch_basic "$command" | BMCOCO_SIM_CONNECT_FRAMES=120 BMCOCO_IP=127.0.0.1 \
            BMCOCO_CMDLINE="root=." "$SIM" > log.txt 2>&1)
    }
    dwch_server "$OUT/dwch_tcp_server.log" 65519
    server=$!
    sleep 1
    dwch_run dwch_tcp "tcp connect 127.0.0.1 65519"
    kill $server 2>/dev/null; wait $server 2>/dev/null
    check_log dwch_tcp "DriveWire channel 0: connected to 127.0.0.1:65519" "tcp connect connects (in the background)"
    if grep -q "got back .*OK connected to 127.0.0.1:65519.*WELCOME" "$OUT/dwch_tcp_server.log" 2>/dev/null; then
        pass "dwch_tcp: the CoCo got OK connected and the server's WELCOME, and sent them back"
    else
        fail dwch_tcp "the CoCo didn't get OK connected and WELCOME (see out/dwch_tcp_server.log)"
    fi
    check_log dwch_tcp "DriveWire channel 0: the call ended" "the server hanging up is noticed"
    dwch_run dwch_fail "tcp connect 127.0.0.1 65520"
    check_log dwch_fail "DriveWire channel 0: can't connect to 127.0.0.1:65520" "a connection nobody answers fails"
    dwch_server "$OUT/dwch_at_server.log" 65521
    server=$!
    sleep 1
    dwch_run dwch_at "ATDT127.0.0.1:65521"
    kill $server 2>/dev/null; wait $server 2>/dev/null
    if grep -q "got back .*CONNECT.*WELCOME" "$OUT/dwch_at_server.log" 2>/dev/null; then
        pass "dwch_at: ATDT: the CoCo got CONNECT and the server's WELCOME"
    else
        fail dwch_at "ATDT: no CONNECT and WELCOME (see out/dwch_at_server.log)"
    fi
    dwch_run dwch_dw "dw disk show"
    for name in dwch_tcp dwch_fail dwch_at dwch_dw; do
        line=$(grep "frames presented" "$OUT/$name/log.txt" | tail -1)
        presented=$(echo "$line" | sed 's/.*: \([0-9]*\) frames presented/\1/')
        if [ "${presented:-0}" -ge 14000 ]; then
            pass "$name: the CoCo kept going ($presented/14000 frames)"
        else
            fail $name "frames presented: $line"
        fi
    done

    becker becker 0
    echo "Becker port: a server slow to answer doesn't stop the CoCo"
    becker becker_slow 300

    echo "The RS-232 Pak and its virtual modem"
    # Color BASIC dials through the Pak's 6551 ($FF68 data, $FF69 status),
    # as a terminal program does, collects what comes back (its echo, the
    # modem's CONNECT and the server's WELCOME) and sends it to the server,
    # which checks it; then +++ (with quiet before and after) and ATH hang
    # up. The connection is made 120 frames late (in the background), and
    # every frame must still be shown. Then a port nothing listens on (NO
    # CARRIER), and the Pak switched off ($FF68 isn't answered).
    rs232_basic() {
        printf '%s\n' "300 type 10 A\$=\"ATDT127.0.0.1:$1\":GOSUB 100\\n" \
            '700 type 20 B$="":FOR J=1 TO 800:IF PEEK(65385) AND 8 THEN B$=B$+CHR$(PEEK(65384))\n' \
            '1300 type 30 NEXT:A$=B$:GOSUB 100\n' \
            '1600 type 40 FOR J=1 TO 1500:NEXT:POKE 65384,43:POKE 65384,43:POKE 65384,43:FOR J=1 TO 1500:NEXT\n' \
            '2300 type 50 A$="ATH":GOSUB 100:END\n' \
            '2700 type 100 FOR I=1 TO LEN(A$):POKE 65384,ASC(MID$(A$,I,1)):NEXT:POKE 65384,13:RETURN\n' \
            '3400 type RUN\n' '9000 audio' '9001 quit'
    }
    for name in rs232 rs232_nc rs232_off; do
        mkdir -p "$OUT/$name/roms"
        for f in "$BMCOCO_ROMS"/*; do ln -s "$f" "$OUT/$name/roms/" 2>/dev/null; done
    done
    python3 - "$OUT/rs232/server.log" <<'EOF' &
import socket, sys
log = open(sys.argv[1], 'w')
s = socket.socket()
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(('127.0.0.1', 65517))
s.listen(1)
s.settimeout(90)
c, _ = s.accept()
log.write('connected\n')
log.flush()
c.sendall(b'WELCOME\r\n')
c.settimeout(90)
got = b''
while True:
    d = c.recv(256)
    if not d:
        break
    got += d
log.write('got back %r\n' % got)
log.write('closed\n')
log.flush()
EOF
    server=$!
    sleep 1
    (cd "$OUT/rs232" && rs232_basic 65517 | BMCOCO_SIM_CONNECT_FRAMES=120 BMCOCO_IP=127.0.0.1 \
        BMCOCO_CMDLINE="root=. rs232=1" "$SIM" > log.txt 2>&1)
    kill $server 2>/dev/null
    wait $server 2>/dev/null
    check_log rs232 "RS-232 Pak: connected to 127.0.0.1:65517" "ATDT connects (in the background)"
    if grep -q "got back .*CONNECT.*WELCOME" "$OUT/rs232/server.log" 2>/dev/null; then
        pass "rs232: the CoCo got CONNECT and the server's WELCOME, and sent them back"
    else
        fail rs232 "the CoCo didn't get CONNECT and WELCOME (see out/rs232/server.log)"
    fi
    if grep -q "got back .*+++" "$OUT/rs232/server.log" && grep -q "^closed" "$OUT/rs232/server.log" && \
       ! grep -q "the call ended" "$OUT/rs232/log.txt"; then
        pass "rs232: +++ and ATH hung up"
    else
        fail rs232 "+++ and ATH didn't hang up (see out/rs232/server.log and log.txt)"
    fi
    # With no rs232= (the Pak is there by default).
    (cd "$OUT/rs232_nc" && rs232_basic 65518 | BMCOCO_SIM_CONNECT_FRAMES=120 BMCOCO_IP=127.0.0.1 \
        BMCOCO_CMDLINE="root=." "$SIM" > log.txt 2>&1)
    check_log rs232_nc "RS-232 Pak: can't connect to 127.0.0.1:65518" "a call nobody answers fails (the Pak there by default)"
    for name in rs232 rs232_nc; do
        line=$(grep "frames presented" "$OUT/$name/log.txt" | tail -1)
        presented=$(echo "$line" | sed 's/.*: \([0-9]*\) frames presented/\1/')
        if [ "${presented:-0}" -ge 9000 ]; then
            pass "$name: the CoCo kept going while dialling ($presented/9000 frames)"
        else
            fail $name "frames presented: $line"
        fi
    done
    (cd "$OUT/rs232_off" && rs232_basic 65518 | BMCOCO_IP=127.0.0.1 \
        BMCOCO_CMDLINE="root=. rs232=0" "$SIM" > log.txt 2>&1)
    if grep -q "RS-232 Pak:" "$OUT/rs232_off/log.txt"; then
        fail rs232_off "the Pak answered while switched off"
    else
        pass "rs232_off: switched off, nothing answers at \$FF68"
    fi

    echo "RS-232 Pak: a reboot during a call hangs up first"
    # A call left open by a reboot would keep the BBS waiting.
    mkdir -p "$OUT/rs232_reboot/roms"
    for f in "$BMCOCO_ROMS"/*; do ln -s "$f" "$OUT/rs232_reboot/roms/" 2>/dev/null; done
    python3 - "$OUT/rs232_reboot/server.log" <<'EOF' &
import socket, sys
log = open(sys.argv[1], 'w')
s = socket.socket()
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(('127.0.0.1', 65519))
s.listen(1)
s.settimeout(60)
c, _ = s.accept()
log.write('connected\n')
log.flush()
c.settimeout(60)
while c.recv(256):
    pass
log.write('closed\n')
log.flush()
EOF
    server=$!
    sleep 1
    (cd "$OUT/rs232_reboot" && printf '%s\n' '300 type 10 A$="ATDT127.0.0.1:65519":GOSUB 100\n' '700 type 20 GOTO 20\n' \
        '1000 type 100 FOR I=1 TO LEN(A$):POKE 65384,ASC(MID$(A$,I,1)):NEXT:POKE 65384,13:RETURN\n' \
        '1700 type RUN\n' '2400 webui reboot' '2500 quit' | BMCOCO_SIM_CONNECT_FRAMES=60 BMCOCO_IP=127.0.0.1 \
        BMCOCO_CMDLINE="root=. rs232=1" "$SIM" > log.txt 2>&1)
    wait $server 2>/dev/null
    check_log rs232_reboot "RS-232 Pak: connected to 127.0.0.1:65519" "the call connects"
    check_log rs232_reboot "reboot requested at frame [0-9]*, 0 connection" "the call is closed before the reboot"

    echo "Calls end when the CoCo that made them is reset or replaced"
    # close_server LOG PORT: accepts a connection and notes when it ends.
    close_server() {
        python3 - "$1" "$2" <<'EOF' &
import socket, sys
log = open(sys.argv[1], 'w')
s = socket.socket()
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(('127.0.0.1', int(sys.argv[2])))
s.listen(1)
s.settimeout(90)
c, _ = s.accept()
log.write('connected\n')
log.flush()
c.settimeout(90)
while c.recv(256):
    pass
log.write('closed\n')
log.flush()
EOF
    }
    # The F12 menu's Machine page, then UP (0x52) or DOWN (0x51) twice
    # from the machine running, from frame F: CoCo 3 up to the CoCo 2B
    # (NTSC), CoCo 2B down to the CoCo 3 (Machine is the 7th item).
    change_machine() {
        local f=$1 key=$2 i out
        out="$f key 0x45 1\n$((f + 1)) key 0x45 0\n"
        f=$((f + 10))
        for i in 1 2 3 4 5 6; do out="$out$f key 0x51 1\n$((f + 1)) key 0x51 0\n"; f=$((f + 4)); done
        out="$out$f key 0x28 1\n$((f + 1)) key 0x28 0\n"
        out="$out$((f + 10)) key $key 1\n$((f + 11)) key $key 0\n$((f + 14)) key $key 1\n$((f + 15)) key $key 0\n"
        echo "$out$((f + 22)) key 0x28 1\n$((f + 23)) key 0x28 0\n"
    }
    pak_call() {
        echo "300 type 10 A\$=\"ATDT127.0.0.1:$1\":GOSUB 100\\\\n\n700 type 20 GOTO 20\\\\n\n"
        echo '1000 type 100 FOR I=1 TO LEN(A$):POKE 65384,ASC(MID$(A$,I,1)):NEXT:POKE 65384,13:RETURN\\n\n1700 type RUN\\n\n'
    }
    for name in pak_f10 pak_machine; do
        mkdir -p "$OUT/$name/roms"
        for f in "$BMCOCO_ROMS"/*; do ln -s "$f" "$OUT/$name/roms/" 2>/dev/null; done
    done
    close_server "$OUT/pak_f10/server.log" 65524
    server=$!
    sleep 1
    (cd "$OUT/pak_f10" && printf "$(pak_call 65524)2400 key 0x43 1\n2401 key 0x43 0\n2600 webui reboot\n2700 quit\n" | \
        BMCOCO_SIM_CONNECT_FRAMES=60 BMCOCO_IP=127.0.0.1 BMCOCO_CMDLINE="root=. machine=coco3 rs232=1" "$SIM" > log.txt 2>&1)
    wait $server 2>/dev/null
    check_log pak_f10 "RS-232 Pak: reset, hanging up" "F10 hangs up the modem's call (DTR off)"
    check_log pak_f10 "closing all connections: 0 open" "the call was closed by the reset"
    close_server "$OUT/pak_machine/server.log" 65525
    server=$!
    sleep 1
    (cd "$OUT/pak_machine" && printf "$(pak_call 65525)$(change_machine 2400 0x52)2600 webui reboot\n2700 quit\n" | \
        BMCOCO_SIM_CONNECT_FRAMES=60 BMCOCO_IP=127.0.0.1 BMCOCO_CMDLINE="root=. rs232=1" "$SIM" > log.txt 2>&1)
    wait $server 2>/dev/null
    check_log pak_machine "RS-232 Pak: the machine changed, hanging up" "another machine hangs up the modem's call"
    check_log pak_machine "closing all connections: 0 open" "the call was closed by the change"
    # A NitrOS-9 channel's call on the built-in DriveWire server (the IDE
    # interface's Becker port), then a CoCo 3 with Disk BASIC: no Becker
    # port, but the channel's call must still end.
    name=dw_machine
    mkdir -p "$OUT/$name/roms"
    for f in "$BMCOCO_ROMS"/*; do ln -s "$f" "$OUT/$name/roms/" 2>/dev/null; done
    rm -f "$OUT/$name/roms/hdblba.rom"
    head -c 8192 /dev/zero > "$OUT/$name/roms/hdblba.rom"
    printf 'machine coco2bus\nmachine-cart ide\n' > "$OUT/$name/xroar.conf"
    close_server "$OUT/$name/server.log" 65526
    server=$!
    sleep 1
    (cd "$OUT/$name" && printf '300 type 5 POKE &HFF42,&H45:POKE &HFF42,0\\n\n500 type 10 A$="tcp connect 127.0.0.1 65526":GOSUB 500\\n\n900 type 20 GOTO 20\\n\n1200 type 500 POKE &HFF42,&H64:POKE &HFF42,0:POKE &HFF42,LEN(A$)+1:FOR I=1 TO LEN(A$):POKE &HFF42,ASC(MID$(A$,I,1)):NEXT\\n\n2100 type 510 POKE &HFF42,13:RETURN\\n\n2400 type RUN\\n\n'"$(change_machine 5000 0x51)"'5400 webui reboot\n5500 quit\n' | \
        BMCOCO_SIM_CONNECT_FRAMES=60 BMCOCO_IP=127.0.0.1 BMCOCO_CMDLINE="root=." "$SIM" > log.txt 2>&1)
    wait $server 2>/dev/null
    if grep -q "^connected" "$OUT/$name/server.log" 2>/dev/null && grep -q "part:coco3" "$OUT/$name/log.txt"; then
        pass "$name: the channel called the server, then the machine changed to a CoCo 3"
    else
        fail $name "no call, or no change of machine (see out/$name)"
    fi
    check_log $name "closing all connections: 0 open" "the channel's call was closed by the change"

    echo "Becker port: a port that isn't a number"
    mkdir -p "$OUT/badport/roms"
    for f in "$BMCOCO_ROMS"/*; do ln -s "$f" "$OUT/badport/roms/" 2>/dev/null; done
    rm -f "$OUT/badport/roms/hdblba.rom"
    head -c 8192 /dev/zero > "$OUT/badport/roms/hdblba.rom"
    printf 'machine coco2bus\nmachine-cart ide\n' > "$OUT/badport/xroar.conf"
    (cd "$OUT/badport" && printf '%s\n' '300 type PRINT PEEK(&HFF41)\n' '400 quit' | \
        BMCOCO_REFRESH=60 BMCOCO_IP=127.0.0.1 \
        BMCOCO_CMDLINE="root=. becker_ip=127.0.0.1 becker_port=65x11" "$SIM" > log.txt 2>&1)
    check_log badport "port \(65x11\) must be a number from 1 to 65535" "a bad port is reported, not tried"
fi

echo
if [ $FAILED -eq 0 ]; then
    echo "All tests passed."
else
    echo "$FAILED test(s) failed."
fi
exit $((FAILED > 0))
