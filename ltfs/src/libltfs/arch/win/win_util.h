/*
**  %Z% %I% %W% %G% %U%
**
**  ZZ_Copyright_BEGIN
**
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
**
**  ZZ_Copyright_END
**
*************************************************************************************
**
** COMPONENT NAME:  IBM Linear Tape File System
**
** FILE NAME:       arch/win/win_util.h
**
** DESCRIPTION:     MinGW (Windows) specific definitions and prototypes
**
** AUTHOR:          Atsushi Abe
**                  IBM Yamato, Japan
**                  PISTE@jp.ibm.com
**
*************************************************************************************
**
** Copyright (C) 2012 OSR Open Systems Resources, Inc.
** 
************************************************************************************* 
*/

#ifndef __WIN_UTIL_H__
#define __WIN_UTIL_H__

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>
#include <unistd.h>
/* Modern MinGW-w64 no longer defines uid_t/gid_t anywhere */
#ifndef __UID_T_TYPE_DEFINED
#define __UID_T_TYPE_DEFINED
typedef unsigned int uid_t;
typedef unsigned int gid_t;
#endif
#include <basetyps.h>  /* Used for UUID related functions */
#include <winsock2.h>
#include <windows.h>
#include <ws2tcpip.h>
#include <errno.h>
#include <direct.h>    /* _mkdir() */

#include "libltfs/ltfslogging.h"

#define WIN32_LEAN_AND_MEAN

/* POSIX group/other permission bits: absent on Windows, so LTFS treats them as
 * 0. Modern mingw-w64 <sys/stat.h> defines them (and may be included ahead of
 * this header via the ICU/<uchar.h> chain), so #undef first to force the
 * Windows values without a redefinition warning. */
#undef S_IRGRP
#undef S_IROTH
#undef S_IRWXG
#undef S_IRWXO
#undef S_IWGRP
#undef S_IWOTH
#define S_IRGRP 0
#define S_IROTH 0
#define S_IRWXG 0
#define S_IRWXO 0
#define S_IWGRP 0
#define S_IWOTH 0

/* The error numbers not defined in MinGW */
#ifndef EIDRM
#define EIDRM      36
#endif

#ifndef ENODATA
#define ENODATA    61
#endif
#ifndef EOPNOTSUPP
#define EOPNOTSUPP 95
#endif
#ifndef ENOBUFS
#define ENOBUFS    105
#endif

#ifndef ETIMEDOUT
#define ETIMEDOUT  110
#endif

#ifndef EUCLEAN
#define EUCLEAN    117
#endif

#ifndef EMSGSIZE
#define EMSGSIZE   122
#endif

#ifndef EPROTONOSUPPORT
#define EPROTONOSUPPORT 123
#endif

#ifndef ECANCELED
#define ECANCELED  125
#endif

#ifndef ENOMEDIUM
#define ENOMEDIUM  135
#endif

/* Definitions for xattr */
#define XATTR_REPLACE 0x0001
#define XATTR_CREATE  0x0002

/* Event Log severities for syslog() (winlog.c) */
#define LOG_ERR     0
#define LOG_WARNING 1
#define LOG_INFO    2
#define LOG_DEBUG   3

/* Dynamic loading */
#define dlopen(filename,flag) (void*)LoadLibrary(filename)
#define dlclose(handle) ((int)!FreeLibrary((HMODULE)(handle)))
#define dlsym(handle,symbol) (void*)GetProcAddress((HMODULE)(handle),(symbol))
const char* dlerror(void);

typedef int64_t	ltfs_time_t;
struct ltfs_timespec {
	ltfs_time_t	tv_sec;
	long		tv_nsec;
};

/* 
 * OSR
 *
 * Pick a more Windows friendly location for the config file
 *
 */
#ifdef LTFS_CONFIG_FILE
#undef LTFS_CONFIG_FILE
#define LTFS_CONFIG_FILE "C:/ProgramData/WinLtfs/ltfs.conf"
#endif

int _asprintf(char **strp, const char *fmt, ...);
#define asprintf _asprintf

/* Text for a Win32 error code (GetLastError()), written into buf */
char *win_strerror(DWORD err, char *buf, size_t size);
void gen_uuid_win(char *uuid_str);
int get_win32_current_timespec(struct ltfs_timespec* now);
struct tm *get_win32_localtime(const ltfs_time_t *timep);
struct tm *get_win32_gmtime(const ltfs_time_t *timep);
char *get_local_timezone(void);
bool local_time_is_utc(void);
char *strcasestr( const char* searchstr, const char* fromstr);

/* Kept over strtok_s: it also swallows the run of delimiters after each token,
 * which config_file.c relies on when it reads the rest of a line. */
#ifndef strtok_r
char *strtok_r(char *str, const char *delim, char **saveptr);
#endif /* !defined(strtok_r) */

/*
 * Explorer drive presentation (DriveIcons registry override). The WinFsp volume
 * label is fixed at mount, so — as HPE StoreOpen's FUSE4Win.dll did — we show the
 * live cartridge name and a per-state icon by writing the drive letter's
 * DriveIcons\{DefaultLabel,DefaultIcon} keys and refreshing Explorer.
 */
enum drive_state {
	DPRES_MOUNTED,      /* an LTFS cartridge is mounted: show its volume name */
	DPRES_NO_MEDIUM,    /* drive empty */
	DPRES_NOT_LTFS,     /* medium present but not a usable LTFS volume */
	DPRES_UNSUPPORTED,  /* medium unsupported/unreadable */
	DPRES_INCONSISTENT, /* index invalid/inconsistent */
	DPRES_ERROR,        /* unhandled error */
};

/* letter is a bare drive letter ("T"); empty/NULL is a no-op (directory mount).
 * label may be NULL/empty for no custom label. Best effort — registry failures
 * are ignored. */
/* HPE's default Explorer label for a state (e.g. "No Cartridge",
 * "Unformatted Cartridge"). DPRES_MOUNTED yields the "LTFS Volume" fallback used
 * only when the cartridge has no name of its own. */
const char *drive_state_label(enum drive_state state);
void set_drive_presentation(const char *letter, const char *label, enum drive_state state);
void clear_drive_presentation(const char *letter);

#ifdef __cplusplus
}
#endif

#endif /* Not for __WIN_UTIL_H__ */
