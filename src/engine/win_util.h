/*
**  ZZ_Copyright_BEGIN
**
**  Licensed Materials - Property of IBM
**
**  IBM Linear Tape File System Single Drive Edition Version 1.3.0.0 for Linux and Mac OS X
**
**  Copyright IBM Corp. 2010, 2012
**
**  This file is part of the IBM Linear Tape File System Single Drive Edition for Linux and Mac OS X
**  (formally known as IBM Linear Tape File System)
**
**  The IBM Linear Tape File System Single Drive Edition for Linux and Mac OS X is free software;
**  you can redistribute it and/or modify it under the terms of the GNU Lesser
**  General Public License as published by the Free Software Foundation,
**  version 2.1 of the License.
**
**  The IBM Linear Tape File System Single Drive Edition for Linux and Mac OS X is distributed in the
**  hope that it will be useful, but WITHOUT ANY WARRANTY; without even the
**  implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
**  See the GNU Lesser General Public License for more details.
**
**  You should have received a copy of the GNU Lesser General Public
**  License along with this library; if not, write to the Free Software
**  Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
**  or download the license from <http://www.gnu.org/licenses/>.
**
**  ZZ_Copyright_END
**
**  Copyright (C) 2012 OSR Open Systems Resources, Inc.
*/

/* Windows helpers shared by the engine, the tape backends and the programs. */

#ifndef __WIN_UTIL_H__
#define __WIN_UTIL_H__

#include <windows.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <errno.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Engine exports. Programs see them as imports, the engine itself as exports. */
#ifdef winltfs_EXPORTS
#define LTFS_API __declspec(dllexport)
#else
#define LTFS_API __declspec(dllimport)
#endif


/* Format into a newly allocated string. Returns its length, or -1 on failure. */
LTFS_API int ltfs_asprintf(char **out, const char *fmt, ...);
int ltfs_vasprintf(char **out, const char *fmt, va_list ap);

/* Text for a Win32 error code (GetLastError()), written into buf. */
char *win_strerror(DWORD err, char *buf, size_t size);

/* New random UUID in its 36-character text form; out must hold 37 bytes. */
int gen_uuid_win(char *out);
LTFS_API void show_runtime_system_info(void);

/* Wide <-> UTF-8 conversions into newly allocated strings; NULL on failure. */
LTFS_API wchar_t *utf8_to_wide(const char *s);
LTFS_API char *wide_to_utf8(const wchar_t *s);

/* Create a directory and any missing parents. Returns 0 or a negative errno-style error. */
LTFS_API int mkdir_p(const char *path);

#ifdef __cplusplus
}
#endif

#endif /* __WIN_UTIL_H__ */
