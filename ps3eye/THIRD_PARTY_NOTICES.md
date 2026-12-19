# Third-party notices

The project as a whole is distributed under GPL-3.0-or-later (see `LICENSE`).
Portions derived from PS3EYEDriver and the Linux gspca_ov534 driver remain
available under GPL-2.0-or-later; GPL-3.0-or-later is compatible with them.

## PS3EYEDriver and Linux gspca_ov534

Initialization tables, capture protocol handling and the debayer algorithm in
`src/ps3eye.cpp` are derived from:

- PS3EYEDriver: https://github.com/opentrack/PS3EYEDriver
- Linux gspca_ov534: https://github.com/torvalds/linux/blob/master/drivers/media/usb/gspca/ov534.c

License information from PS3EYEDriver:

```
License information for PS3EYEDriver
------------------------------------

The license of the PS3EYEDriver is MIT (for newly-written code) and GPLv2 for
all code derived from the Linux Kernel Driver (ov534) sources.

In https://github.com/inspirit/PS3EYEDriver/pull/3, Eugene Zatepyakin writes:

    "all of my code is MIT licensed and to tell the truth i didnt check Linux
    p3eye version license. as far as i know it was contributed to Linux by some
    devs who decided to do it on their own..."

The code is based on the Linux driver for the PSEye, which can be found here:

http://git.kernel.org/cgit/linux/kernel/git/torvalds/linux.git/tree/drivers/media/usb/gspca/ov534.c

/*
 * ov534-ov7xxx gspca driver
 *
 * Copyright (C) 2008 Antonio Ospite <ospite@studenti.unina.it>
 * Copyright (C) 2008 Jim Paris <jim@jtan.com>
 * Copyright (C) 2009 Jean-Francois Moine http://moinejf.free.fr
 *
 * Based on a prototype written by Mark Ferrell <majortrips@gmail.com>
 * USB protocol reverse engineered by Jim Paris <jim@jtan.com>
 * https://jim.sh/svn/jim/devl/playstation/ps3/eye/test/
 *
 * PS3 Eye camera enhanced by Richard Kaswy http://kaswy.free.fr
 * PS3 Eye camera - brightness, contrast, awb, agc, aec controls
 *                  added by Max Thrun <bear24rw@gmail.com>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
 */
```

## stb_image_write

`third_party/stb/stb_image_write.h` is stb_image_write v1.19 by Sean Barrett
(and contributors), dual-licensed MIT / public domain:

```
ALTERNATIVE A - MIT License
Copyright (c) 2017 Sean Barrett
Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
of the Software, and to permit persons to whom the Software is furnished to do
so, subject to the following conditions:
The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.
THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

ALTERNATIVE B - Public Domain (www.unlicense.org)
This is free and unencumbered software released into the public domain.
```

## libwdi / Zadig

libwdi was used as a reference for the WinUSB INF conventions and for
understanding self-signed driver catalog installation. No libwdi source code or
binary is included in, or linked into, this project.

## Windows driver signing certificate

The catalog `driver/ps3eye_winusb.cat` is signed with a locally generated
self-signed certificate (`driver/ps3eye_driver.cer`,
`CN=PS3 Eye WinUSB (self-signed)`, thumbprint
`4D16783A630D16999D7AAE7CB16DB1E36699C310`). The corresponding private key is
not part of this project. The certificate is trusted only if the user imports
it into the Windows certificate stores via `scripts/install-driver.ps1`.
