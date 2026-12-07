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
** FILE NAME:       arch/time_internal.c
**
** DESCRIPTION:     Implements platform-specific time functions.
**
** AUTHOR:          Michael A. Richmond
**                  IBM Almaden Research Center
**                  mar@almaden.ibm.com
**
*************************************************************************************
**
**  (C) Copyright 2015, 2016 Hewlett Packard Enterprise Development LP
**
*************************************************************************************
*/

#include <string.h>
#include "engine/time_internal.h"

/* FILETIME counts 100ns intervals since 1601-01-01 UTC; this is its value at 1970-01-01 */
#define FILETIME_UNIX_EPOCH 116444736000000000ULL

int get_current_timespec(struct ltfs_timespec *now)
{
	FILETIME ft;
	uint64_t t;

	GetSystemTimePreciseAsFileTime(&ft);
	t = (((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime) - FILETIME_UNIX_EPOCH;
	now->tv_sec = (ltfs_time_t)(t / 10000000);
	now->tv_nsec = (long)(t % 10000000) * 100;
	return normalize_ltfs_time(now);
}

struct tm *get_localtime(const ltfs_time_t *timep)
{
	static struct tm result;
	__time64_t t = *timep;

	/* The CRT only converts 1970-3000; show a time outside that in UTC rather than failing */
	if (_localtime64_s(&result, &t) != 0)
		ltfs_gmtime(timep, &result);
	return &result;
}

struct tm *get_gmtime(const ltfs_time_t *timep)
{
	static struct tm result;

	return ltfs_gmtime(timep, &result);
}

const char *get_local_timezone(void)
{
	static char name[64];
	DYNAMIC_TIME_ZONE_INFORMATION tz;

	if (GetDynamicTimeZoneInformation(&tz) == TIME_ZONE_ID_INVALID ||
		!WideCharToMultiByte(CP_UTF8, 0, tz.StandardName, -1, name, sizeof(name), nullptr, nullptr))
		return "unknown";
	return name;
}

/* Asks Windows rather than comparing zone names, which are localized */
bool local_time_is_utc(void)
{
	TIME_ZONE_INFORMATION tz;
	DWORD id = GetTimeZoneInformation(&tz);

	return tz.Bias == 0 && (id == TIME_ZONE_ID_UNKNOWN || tz.DaylightBias == 0);
}

ltfs_time_t ltfs_timegm(struct tm *t)
{
	int tmp;
	int64_t rel;

	tmp = (t->tm_mon - 13) / 12;
	rel = 86400LL * ((1461 * (t->tm_year + 6700 + tmp)) / 4
	                 + (367 * (t->tm_mon - 1 - 12 * tmp)) / 12
	                 - (3 * ((t->tm_year + 6800 + tmp) / 100)) / 4
	                 + t->tm_mday - 2472663)
	      + 3600 * t->tm_hour + 60 * t->tm_min + t->tm_sec;

	return rel;
}


static int ltfs_get_days_of_year(int64_t nYear)
{
	int nDays = ((nYear % 400) == 0 || (((nYear % 100) != 0) && ((nYear % 4) == 0))) ?
		366 : 365;
	return nDays;
}

static int ltfs_get_mday_from_yday(int64_t nYear, int nYday, int* pnMonth)
{
	int i = 0;
	int nMday = nYday;
	int nMonth = -1;
	int anDaysOfMonth[] = {
		31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31,
	};
	anDaysOfMonth[1] = (ltfs_get_days_of_year(nYear) == 365) ? 28 : 29;
	for (i = 0; i < 12; i++) {
		if (nMday < anDaysOfMonth[i]) {
			nMonth = i;
			break;
		}
		nMday -= anDaysOfMonth[i];
	}
	if (pnMonth) {
		*pnMonth = nMonth;
	}
	if (nMday < 0 || 12 <= i) {
		nMday = -2;
	}
	// Note: like struct tm, nYday and nMonth are 0 origin but
	//       nMday is 1 origin.
	nMday++;
	return nMday;
}

struct tm *ltfs_gmtime(const ltfs_time_t *timep, struct tm *result)
{
	int n;
	int64_t nSrcTime  = *timep;
	int64_t nYears = 0;
	int64_t nYday = 0;
	int nDaysOfYear = 0;

	// cyclic periods in terms leap years
	int64_t nDays4Y   =   1461; //   4 years = (365 days ) *  4 + 1
	int64_t nDays100Y =  36524; // 100 years = (  4 years) * 25 - 1
	int64_t nDays400Y = 146097; // 400 years = (100 years) *  4 + 1
	int64_t n400Y, n100Y, n4Y, n1Y;

	memset(result, 0, sizeof(struct tm));

	n = nSrcTime % 60;	// n = seconds
	nSrcTime /= 60;	// nSrcTime is in minutes
	if (0 <= n) {
		result->tm_sec  = n;
	}
	else {
		result->tm_sec  = n + 60;
		nSrcTime--;
	}

	n = nSrcTime % 60;	// n = minutes
	nSrcTime /= 60;	// nSrcTime is in hours
	if (0 <= n) {
		result->tm_min  = n;
	}
	else {
		result->tm_min  = n + 60;
		nSrcTime--;
	}

	n = nSrcTime % 24;	// n = hours
	nSrcTime /= 24;	// nSrcTime is in days
	if (0 <= n) {
		result->tm_hour  = n;
	}
	else {
		result->tm_hour  = n + 24;
		nSrcTime--;
	}

	// now nSrcTime is number of days since 1970-01-01
	// 2000-03-01 00:00:00 may be a good point to be set as the
	// reference point since it is a boundary of periods of the 400 years
	//         0 = time_t of 1970-01-01 00:00:00
	// 951868800 = time_t of 2000-03-01 00:00:00
	//     11017 = 951868800 / 60 / 60 / 24
	// number of days since 1970-01-01 to 2000-03-01 is 11017
	nSrcTime -= 11017;
	// now nSrcTime is number of days since 2000-03-01
	// wday of 2000-03-01 is 3
	result->tm_wday = (nSrcTime + 3) % 7;
	if (result->tm_wday < 0) {
		result->tm_wday += 7;
	}
	// calculate years since 2000-03-01
	n400Y = nSrcTime / nDays400Y;
	nYears += n400Y * 400;
	nSrcTime %= nDays400Y;
	n100Y = nSrcTime / nDays100Y;
	nYears += n100Y * 100;
	nSrcTime %= nDays100Y;
	if (n100Y == 4) {
		nSrcTime--;
	}
	n4Y = nSrcTime / nDays4Y;
	nYears += n4Y * 4;
	nSrcTime %= nDays4Y;
	if (n100Y < 0 && n4Y == 0) {
		nSrcTime++;
	}
	n1Y = nSrcTime / 365;
	nYears += n1Y;
	nSrcTime %= 365;
	if (n1Y == 4) {
		nSrcTime--;
	}
	if (n1Y < 0) {
		if (!(n100Y < 0 && n4Y == 0)) {
			nSrcTime++;
		}
	}
	// now nSrcTime is offset from March 1st.
	nDaysOfYear = ltfs_get_days_of_year(nYears + 2000);
	nYday = nSrcTime + 31 + 28 + (nDaysOfYear - 365);
	if (nDaysOfYear <= nYday) {
		nYears++;
		nYday -= nDaysOfYear;
	}
	else if (nYday < 0) {
		nDaysOfYear = ltfs_get_days_of_year((--nYears) + 2000);
		nYday += nDaysOfYear;
	}
	result->tm_yday = (int)nYday;
	result->tm_mday = ltfs_get_mday_from_yday((int)(nYears + 2000), (int)nYday, &(result->tm_mon));
	result->tm_year = (int)(nYears + 2000 - 1900);
	result->tm_isdst = -1;
	return result;
}

