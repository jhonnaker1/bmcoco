//
// webui_media.h - the web UI's media endpoints: what is in the Atari's
// drives, cartridge slot and cassette recorder, and inserting and ejecting.
//
// BMA800XL - A bare metal Atari 800XL emulator for Raspberry Pi
// Copyright (C) 2026 aminch <https://github.com/aminch>
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.
//
// Sources: BMC64's src/webui/webui_fs.h (WebUiFsDriveAttach,
// WebUiFsDrivesJson, WebUiFsCartJson).
//
// Modified for BMCoco: the CoCo's drives 0 to 3, cassette, cartridge and
// hard disks 0 and 1.
//

#ifndef _webui_media_h
#define _webui_media_h

class CSocket;

// Writes the "drives", "cart", "cassette" and "hard_disks" fields for GET
// /api/status (without the surrounding braces). Asks the emulator for an
// up-to-date record and waits for it briefly. Returns the length, or -1 if
// it doesn't fit.
int WebUiMediaJson(char *out, unsigned size);

// POST /api/drive/attach?unit=0..3&vol=SD&path=/dir/file.dsk
void WebUiMediaDriveAttach(CSocket *socket, const char *query);
// POST /api/drive/detach?unit=0..3
void WebUiMediaDriveDetach(CSocket *socket, const char *query);
// POST /api/cart/detach: as the menu's Cartridge > None (the machine
// restarts).
void WebUiMediaCartDetach(CSocket *socket);
// POST /api/tape/attach?vol=SD&path=/dir/file.cas
void WebUiMediaTapeAttach(CSocket *socket, const char *query);
// POST /api/tape/detach
void WebUiMediaTapeDetach(CSocket *socket);
// POST /api/hard-disk/attach?unit=0..1&vol=SD&path=/dir/file.vhd
void WebUiMediaHardDiskAttach(CSocket *socket, const char *query);
// POST /api/hard-disk/detach?unit=0..1
void WebUiMediaHardDiskDetach(CSocket *socket, const char *query);

#endif
