/*
**  %Z% %I% %W% %G% %U%
**
**  ZZ_Copyright_BEGIN
**
**
**  Licensed Materials - Property of IBM
**
**  IBM Linear Tape File System Single Drive Edition Version 2.2.0.2 for Linux and Mac OS X
**
**  Copyright IBM Corp. 2010, 2014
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
** FILE NAME:       time_internal.h
**
** DESCRIPTION:     Prototypes for platform-specific time functions.
**
** AUTHOR:          Michael A. Richmond
**                  IBM Almaden Research Center
**                  mar@almaden.ibm.com
**
*************************************************************************************
*/

#ifndef time_internal_h_
#define time_internal_h_

#include "engine/win_util.h"
#include <time.h>

/* Seconds and nanoseconds since 1970-01-01 UTC, as LTFS indexes record them. */
typedef int64_t ltfs_time_t;
struct ltfs_timespec {
	ltfs_time_t tv_sec;
	long        tv_nsec;
};

#define TIMER_TYPE_TIMESPEC (0x0000000000000000) /* trace time stamps are seconds and nanoseconds */

#pragma pack(push, 1)
struct timer_info {
	uint64_t type;
	uint64_t base;
};
#pragma pack(pop)

#define LTFS_TIME_T_MAX (253402300799) /* 9999/12/31 23:59:59 UTC */
#define LTFS_TIME_T_MIN (-62167219200) /* 0000/01/01 00:00:00 UTC */
#define LTFS_TIME_OUT_OF_RANGE    (1)  /* Time stamp is out of range */
#define LTFS_NSEC_MAX   (999999999)    /* MAX of nano sec */
#define LTFS_NSEC_MIN   (0)            /* MIN of nano sec */

#define timer_sub(a, b, result)   do {     (result)->tv_sec = (a)->tv_sec - (b)->tv_sec;     (result)->tv_nsec = (a)->tv_nsec - (b)->tv_nsec;     if ((result)->tv_nsec < 0) {       --(result)->tv_sec;       (result)->tv_nsec += 1000000000;     }   } while (0)

ltfs_time_t ltfs_timegm(struct tm *t);
struct tm *ltfs_gmtime(const ltfs_time_t *timep, struct tm *result);

/* Broken-down local or UTC time for display. Not thread-safe: the result is a static buffer. */
LTFS_API struct tm *get_localtime(const ltfs_time_t *timep);
LTFS_API struct tm *get_gmtime(const ltfs_time_t *timep);

/* Name of the local time zone, and whether local time is UTC. */
LTFS_API const char *get_local_timezone(void);
LTFS_API bool local_time_is_utc(void);

/* Clamp a time stamp into the range LTFS can record. Returns LTFS_TIME_OUT_OF_RANGE if it was clamped. */
static inline int normalize_ltfs_time(struct ltfs_timespec *t)
{
	int ret = LTFS_TIME_OUT_OF_RANGE;

	if (t->tv_sec > (ltfs_time_t)LTFS_TIME_T_MAX) {
		t->tv_sec = (ltfs_time_t)LTFS_TIME_T_MAX;
		t->tv_nsec = LTFS_NSEC_MAX;
	} else if (t->tv_sec < (ltfs_time_t)LTFS_TIME_T_MIN) {
		t->tv_sec = (ltfs_time_t)LTFS_TIME_T_MIN;
		t->tv_nsec = LTFS_NSEC_MIN;
	} else
		ret = 0;

	return ret;
}

/* Current time. Returns LTFS_TIME_OUT_OF_RANGE if the clock is outside what LTFS can record. */
int get_current_timespec(struct ltfs_timespec *now);

/*
 * Trace time stamps: seconds in the high 32 bits and nanoseconds in the low 32 bits,
 * measured on the monotonic performance counter from a start point.
 */
typedef int64_t _time_stamp_t;

static inline void __get_time(_time_stamp_t *t)
{
	LARGE_INTEGER now;

	QueryPerformanceCounter(&now);
	*t = now.QuadPart;
}

static inline int get_timer_info(struct timer_info *ti)
{
	ti->type = TIMER_TYPE_TIMESPEC;
	ti->base = 0;
	return 0;
}

static inline uint64_t get_time_stamp(_time_stamp_t *start)
{
	LARGE_INTEGER now, freq;
	int64_t ticks;
	uint64_t sec, nsec;

	QueryPerformanceCounter(&now);
	QueryPerformanceFrequency(&freq);
	ticks = now.QuadPart - *start;
	sec = (uint64_t)(ticks / freq.QuadPart);
	nsec = (uint64_t)((ticks % freq.QuadPart) * 1000000000 / freq.QuadPart);
	return ((sec & 0xFFFFFFFF) << 32) | (nsec & 0xFFFFFFFF);
}

#endif /* time_internal_h_ */
