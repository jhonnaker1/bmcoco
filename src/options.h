//
// options.h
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
// Modified for BMCoco.
//
// Reads key=value options from cmdline.txt on the SD card, and from
// bmcoco.cfg, where the BMCoco menu saves its settings (settings.h). A
// setting in bmcoco.cfg wins over the same option in cmdline.txt.
//

#ifndef BMCOCO_OPTIONS_H_
#define BMCOCO_OPTIONS_H_

#include <circle/bcmpropertytags.h>

#define OPTIONS_MAX 32

class Options {
public:
  Options(void);

  // Value of option NAME, or DEFAULT_VALUE if it was not given.
  const char *Get(const char *name, const char *default_value = 0) const;
  int GetInt(const char *name, int default_value) const;
  double GetDouble(const char *name, double default_value) const;
  bool GetBool(const char *name, bool default_value) const;

  static Options *Get(void);

private:
  TPropertyTagCommandLine m_TagCommandLine;
  int m_nCount;
  const char *m_pName[OPTIONS_MAX];
  const char *m_pValue[OPTIONS_MAX];

  static Options *s_pThis;
};

#endif
