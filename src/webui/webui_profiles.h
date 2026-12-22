//
// webui_profiles.h - the web UI's profile endpoints.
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
// Source: BMA800XL's src/webui/webui_profiles.h.
//
// Modified for BMCoco.
//

#ifndef _webui_profiles_h
#define _webui_profiles_h

class CSocket;

// GET /api/profiles: every profile, with what it sets up.
void WebUiProfiles(CSocket *socket);
// POST /api/profiles/switch?id=: switches and reboots (queued to the
// emulator).
void WebUiProfileSwitch(CSocket *socket, const char *query);
// POST /api/profiles/rename?id=&name=
void WebUiProfileRename(CSocket *socket, const char *query);
// POST /api/profiles/delete?id=
void WebUiProfileDelete(CSocket *socket, const char *query);

#endif
