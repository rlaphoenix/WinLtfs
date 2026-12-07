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
** FILE NAME:       ltfs_thread.h
**
** DESCRIPTION:     LTFS thread operation imprementation
**
** AUTHORS:         Atsushi Abe
**                  IBM Tokyo Lab., Japan
**                  piste@jp.ibm.com
**
*************************************************************************************
*/

#ifndef __LTFS_THREAD_H__
#define __LTFS_THREAD_H__

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <errno.h>
#include <process.h>
#include <windows.h>

/* Every lock must be released by the thread that acquired it (an SRWLOCK requirement). */
typedef SRWLOCK            ltfs_thread_mutex_t;
typedef CONDITION_VARIABLE ltfs_thread_cond_t;
typedef HANDLE             ltfs_thread_t;
typedef unsigned           ltfs_thread_return;

#define LTFS_THREAD_RC_NULL    (0)

static inline int ltfs_thread_mutex_init(ltfs_thread_mutex_t *mutex)
{
	InitializeSRWLock(mutex);
	return 0;
}

static inline int ltfs_thread_mutex_destroy([[maybe_unused]] ltfs_thread_mutex_t *mutex)
{
	/* SRW locks hold no resources */
	return 0;
}

static inline int ltfs_thread_mutex_lock(ltfs_thread_mutex_t *mutex)
{
	AcquireSRWLockExclusive(mutex);
	return 0;
}

static inline int ltfs_thread_mutex_unlock(ltfs_thread_mutex_t *mutex)
{
	ReleaseSRWLockExclusive(mutex);
	return 0;
}

static inline int ltfs_thread_cond_init(ltfs_thread_cond_t *cond)
{
	InitializeConditionVariable(cond);
	return 0;
}

static inline int ltfs_thread_cond_destroy([[maybe_unused]] ltfs_thread_cond_t *cond)
{
	/* condition variables hold no resources */
	return 0;
}

static inline int ltfs_thread_cond_signal(ltfs_thread_cond_t *cond)
{
	WakeConditionVariable(cond);
	return 0;
}

static inline int ltfs_thread_cond_broadcast(ltfs_thread_cond_t *cond)
{
	WakeAllConditionVariable(cond);
	return 0;
}

static inline int ltfs_thread_cond_wait(ltfs_thread_cond_t *cond, ltfs_thread_mutex_t *mutex)
{
	SleepConditionVariableSRW(cond, mutex, INFINITE, 0);
	return 0;
}

static inline int ltfs_thread_cond_timedwait(ltfs_thread_cond_t *cond, ltfs_thread_mutex_t *mutex,
											 const int sec)
{
	if (!SleepConditionVariableSRW(cond, mutex, (DWORD)sec * 1000, 0))
		return GetLastError() == ERROR_TIMEOUT ? ETIMEDOUT : EINVAL;
	return 0;
}

static inline int ltfs_thread_create(ltfs_thread_t *thread,
									 ltfs_thread_return (*start_routine) (void *),
									 void *arg)
{
	*thread = (HANDLE)_beginthreadex(nullptr, 0, start_routine, arg, 0, nullptr);
	return *thread ? 0 : errno;
}

static inline int ltfs_thread_join(ltfs_thread_t thread)
{
	WaitForSingleObject(thread, INFINITE);
	CloseHandle(thread);
	return 0;
}

static inline uint32_t ltfs_get_thread_id(void)
{
	return GetCurrentThreadId();
}

#ifdef __cplusplus
}
#endif

#endif /* __LTFS_THREAD_H__ */
