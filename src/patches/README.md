# BMCoco Patches

## Circle

The following patches are applied by `make_all.sh`, in this order, while
preparing the Circle dependency. They carry changes that are not part of the
checked-out upstream revision. `make_all.sh --skip-patches` (and
`build_sdcard.sh --skip-patches`) leave Circle as it is.

Patches are applied to the submodule revisions pinned by circle-stdlib v21
(Circle 51.1.1, tag `Step51.1.1`), the same revisions BMC64 uses.

| Patch | Description |
| --- | --- |
| `circle_bolt_keyboard_patch.diff` | Adds Logitech Bolt keyboard receiver support (from BMC64). |
| `circle_linux_bug_patch.diff` | Turns off `BUG_ON`. Circle's Linux emulation, which VCHIQ uses for the display and sound, asserts with `BUG_ON` that it only runs on core 0; BMCoco calls it from core 1, where the emulator runs (as BMC64 does with VICE). Without it the Pi halts with `mutex.cpp(9): assertion failed`. From BMC64's `circle_patch.diff`. |
| `circle_sysconfig_patch.diff` | Enables multi-core support and the USB FIQ in `sysconfig.h`. From BMC64's `circle_patch.diff`. Also saves the floating point registers on interrupts on the Pi Zero, as Circle already does on the Pi 2 and later with GCC 12 or newer; on its one core, interrupts would otherwise clobber the emulator's (BMC64's Pi Zero build does the same). |
| `circle_tcp_min_rto_option_patch.diff` | Adds `CSocket::SetOptionMinRetransmissionTimeout()`, which lowers TCP's minimum retransmission timeout (1 s by default, as RFC 6298 recommends) for one connection. A FujiNet waits at most 500 ms for each byte of a DriveWire command; on Wi-Fi a packet from the Pi lost now and then was sent again only a second later, too late, and the command failed (CRC errors) and the two sides went out of step (hangs). The Becker port's connection uses 300 ms (above the 200 to 250 ms other stacks hold back ACKs); the web UI and the rest keep the default. Written against Circle's develop branch, to be offered upstream. |
| `circle_tcp_receive_window_patch.diff` | Adds `CTCPConnection::SetReceiveWindow()`, which sets the TCP receive window, in segments, for connections opened after it (1 to 44; Circle's default is 10). BMCoco uses 10 on Ethernet and 44 (64,240 bytes, the largest that fits without window scaling) on Wi-Fi, for faster web UI uploads. From BMC64. |

XRoar is not patched; see `docs/UPDATING.md`.
