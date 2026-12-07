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

#include "engine/win_util.h"
#include "engine/ltfslogging.h"
#include "engine/ltfs_error.h"

#include <rpc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int ltfs_vasprintf(char **out, const char *fmt, va_list ap)
{
	va_list copy;
	int len;

	va_copy(copy, ap);
	len = _vscprintf(fmt, copy);
	va_end(copy);
	if (len < 0 || !(*out = malloc((size_t)len + 1)))
		return -1;
	vsnprintf(*out, (size_t)len + 1, fmt, ap);
	return len;
}

int ltfs_asprintf(char **out, const char *fmt, ...)
{
	va_list ap;
	int len;

	va_start(ap, fmt);
	len = ltfs_vasprintf(out, fmt, ap);
	va_end(ap);
	return len;
}

char *win_strerror(DWORD err, char *buf, size_t size)
{
	DWORD n = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
			nullptr, err, 0, buf, (DWORD)size, nullptr);

	if (n == 0)
		snprintf(buf, size, "Windows error %lu", (unsigned long)err);
	else
		while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' '))
			buf[--n] = '\0';
	return buf;
}

/* A new random UUID as 36 characters and a terminator */
int gen_uuid_win(char *out)
{
	UUID id;
	RPC_CSTR str;

	if (UuidCreate(&id) != RPC_S_OK || UuidToStringA(&id, &str) != RPC_S_OK)
		return -LTFS_NO_MEMORY;
	memcpy(out, str, 37);
	RpcStringFreeA(&str);
	return 0;
}

wchar_t *utf8_to_wide(const char *s)
{
	int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, nullptr, 0);
	wchar_t *w;

	if (n <= 0 || !(w = malloc(n * sizeof(wchar_t))))
		return nullptr;
	MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, w, n);
	return w;
}

char *wide_to_utf8(const wchar_t *s)
{
	int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s, -1, nullptr, 0, nullptr, nullptr);
	char *u;

	if (n <= 0 || !(u = malloc(n)))
		return nullptr;
	WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s, -1, u, n, nullptr, nullptr);
	return u;
}

int mkdir_p(const char *path)
{
	wchar_t *w = utf8_to_wide(path), *p;
	DWORD attr;

	if (!w)
		return -EINVAL;
	/* Try each ancestor in turn; only whether the full path ends up a directory matters */
	for (p = w + 1; ; p++) {
		wchar_t c = *p;
		if (c != L'\\' && c != L'/' && c != L'\0')
			continue;
		*p = L'\0';
		CreateDirectoryW(w, nullptr);
		*p = c;
		if (!c)
			break;
	}
	attr = GetFileAttributesW(w);
	free(w);
	if (attr == INVALID_FILE_ATTRIBUTES)
		return -EIO;
	return (attr & FILE_ATTRIBUTE_DIRECTORY) ? 0 : -ENOTDIR;
}

NTSYSAPI LONG NTAPI RtlGetVersion(PRTL_OSVERSIONINFOW info);

void show_runtime_system_info(void)
{
	RTL_OSVERSIONINFOW v = { .dwOSVersionInfoSize = sizeof(v) };

	ltfsmsg(LTFS_INFO, "17086I", __clang_major__, __clang_minor__, __clang_patchlevel__);
	if (RtlGetVersion(&v) == 0)
		ltfsmsg(LTFS_INFO, "17087I", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
}
