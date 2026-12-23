# BMCoco Patches

## Circle

The following patches are applied by `make_all.sh`, in this order, while
preparing the Circle dependency. They carry changes that are not part of the
checked-out upstream revision. `make_all.sh --skip-patches` (and
`build_sdcard.sh --skip-patches`) leave Circle and circle-newlib as they are.

Patches are applied to the submodule revisions pinned by circle-stdlib v21
(Circle 51.1.1, tag `Step51.1.1`), the same revisions BMC64 uses.

| Patch | Description |
| --- | --- |
| `circle_bolt_keyboard_patch.diff` | Adds Logitech Bolt keyboard receiver support (from BMC64). |
| `circle_fatfs_exfat_patch.diff` | Turns on FatFs's exFAT (`FF_FS_EXFAT` in `addon/fatfs/ffconf.h`): USB sticks over 32 GB usually come formatted exFAT. It changes FatFs's structures, so circle-newlib is built with it too (`make_all.sh` builds both; run `clean_all.sh` first after updating). From BMAmiga, by way of BMDOS. |
| `circle_fatfs_fastseek_patch.diff` | Turns on FatFs's fast seek (`FF_USE_FASTSEEK` in `addon/fatfs/ffconf.h`), for `newlib_fastseek_patch.diff`. It changes FatFs's `FIL`, so circle-newlib must be built with it too (`make_all.sh` builds both). From BMNeXT. |
| `circle_linux_bug_patch.diff` | Turns off `BUG_ON`. Circle's Linux emulation, which VCHIQ uses for the display and sound, asserts with `BUG_ON` that it only runs on core 0; BMCoco calls it from core 1, where the emulator runs (as BMC64 does with VICE). Without it the Pi halts with `mutex.cpp(9): assertion failed`. From BMC64's `circle_patch.diff`. |
| `circle_property_tags_lock_patch.diff` | `CBcmPropertyTags` (`lib/bcmpropertytags.cpp`) fills one shared coherent page with each request to the firmware and copies the answer back out of it, and only the mailbox in between was locked: with the Pi 5's fan reading the temperature on core 0 while the emulator's core asked for something else, one request could replace the other and an answer reach the wrong core (in BMDOS the log once had the fan at 2,400,000 °C, the clock in kHz). A second spinlock holds the page for the whole request (not in early use, as the mailbox's). From BMDOS; Circle's develop branch has the same fix (#774). |
| `circle_sysconfig_patch.diff` | Enables multi-core support and the USB FIQ in `sysconfig.h`. From BMC64's `circle_patch.diff`. Also saves the floating point registers on interrupts on the Pi Zero, as Circle already does on the Pi 2 and later with GCC 12 or newer; on its one core, interrupts would otherwise clobber the emulator's (BMC64's Pi Zero build does the same). |
| `circle_tcp_min_rto_option_patch.diff` | Adds `CSocket::SetOptionMinRetransmissionTimeout()`, which lowers TCP's minimum retransmission timeout (1 s by default, as RFC 6298 recommends) for one connection. A FujiNet waits at most 500 ms for each byte of a DriveWire command; on Wi-Fi a packet from the Pi lost now and then was sent again only a second later, too late, and the command failed (CRC errors) and the two sides went out of step (hangs). The Becker port's connection uses 300 ms (above the 200 to 250 ms other stacks hold back ACKs); the web UI and the rest keep the default. Written against Circle's develop branch, to be offered upstream. |
| `circle_tcp_receive_window_patch.diff` | Adds `CTCPConnection::SetReceiveWindow()`, which sets the TCP receive window, in segments, for connections opened after it (1 to 44; Circle's default is 10). BMCoco uses 10 on Ethernet and 44 (64,240 bytes, the largest that fits without window scaling) on Wi-Fi, for faster web UI uploads. From BMC64. |
| `circle_usb_mouse_usage_page_patch.diff` | Circle's USB mouse driver took usages 1 (Pointer) and 2 (Mouse), and X, Y and Wheel, from any usage page, so a receiver with a vendor-specific collection using those numbers before the real mouse (the Geezer 2.4G set, `1ea7:0066`) was read wrongly and its mouse never moved. Only the Generic Desktop page's usages count now, a report must have the mouse's report ID, and the layout starts cleared (as upstream Circle's 0ca3147). From BMAmiga, by way of BMDOS. |

## circle-newlib

Circle's C library, patched by `make_all.sh` after Circle.

| Patch | Description |
| --- | --- |
| `newlib_fastseek_patch.diff` | Fast seek for files of 1 MB or more opened as they are (hard disk images): their cluster map is made when they are opened, so a seek back no longer follows the cluster chain from the file's start, a read from the SD card for every 128 clusters. A file in fast seek mode can't grow, so the map is let go before a write or seek past its end, and before truncating. From BMNeXT. |

XRoar is not patched; see `docs/UPDATING.md`.
