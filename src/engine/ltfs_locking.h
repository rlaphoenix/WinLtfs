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
** FILE NAME:       ltfs_locking.h
**
** DESCRIPTION:     LTFS locking method imprementation
**                  Multi-reader single-writer lock implementation.
**
** AUTHORS:         Mark A. Smith
**                  IBM Almaden Research Center
**                  mark1smi@us.ibm.com
**
**                  Atsushi Abe
**                  IBM Tokyo Lab., Japan
**                  piste@jp.ibm.com
**
*************************************************************************************
*/

#ifndef __LTFS_LOCKING_H__
#define __LTFS_LOCKING_H__

#ifdef __cplusplus
extern "C" {
#endif

/* HPE: We don't have access to this file. */
/* Do nothing */

#include "engine/ltfs_thread.h"

typedef ltfs_thread_mutex_t ltfs_mutex_t;

static inline int ltfs_mutex_init(ltfs_mutex_t *mutex)
{
	return ltfs_thread_mutex_init(mutex);
}

static inline int ltfs_mutex_destroy(ltfs_mutex_t *mutex)
{
	return ltfs_thread_mutex_destroy(mutex);
}

static inline int ltfs_mutex_lock(ltfs_mutex_t *mutex)
{
	return ltfs_thread_mutex_lock(mutex);
}

static inline int ltfs_mutex_unlock(ltfs_mutex_t *mutex)
{
	return ltfs_thread_mutex_unlock(mutex);
}

/*
 * Multi-reader single-writer lock. Readers hold 'lock' shared and writers hold
 * it exclusive. Writers also hold 'gate' for as long as they write: readers
 * pass through the gate on the way in, so a waiting writer holds off new
 * readers, and writetoread_mrsw can trade the exclusive hold for a shared one
 * without another writer getting in between.
 */
typedef struct MultiReaderSingleWriter {
	SRWLOCK gate;
	SRWLOCK lock;
	volatile LONG read_count;
	uint32_t writer; /* a write lock is held */
} MultiReaderSingleWriter;

static inline int
init_mrsw(MultiReaderSingleWriter *mrsw)
{
	InitializeSRWLock(&mrsw->gate);
	InitializeSRWLock(&mrsw->lock);
	mrsw->read_count = 0;
	mrsw->writer = 0;
	return 0;
}

static inline void
destroy_mrsw([[maybe_unused]] MultiReaderSingleWriter *mrsw)
{
	/* SRW locks hold no resources */
}

static inline void
acquirewrite_mrsw(MultiReaderSingleWriter *mrsw)
{
	AcquireSRWLockExclusive(&mrsw->gate);
	AcquireSRWLockExclusive(&mrsw->lock);
	mrsw->writer = 1;
}

static inline void
releasewrite_mrsw(MultiReaderSingleWriter *mrsw)
{
	mrsw->writer = 0;
	ReleaseSRWLockExclusive(&mrsw->lock);
	ReleaseSRWLockExclusive(&mrsw->gate);
}

static inline void
acquireread_mrsw(MultiReaderSingleWriter *mrsw)
{
	AcquireSRWLockShared(&mrsw->gate);
	ReleaseSRWLockShared(&mrsw->gate);
	AcquireSRWLockShared(&mrsw->lock);
	InterlockedIncrement(&mrsw->read_count);
}

static inline void
releaseread_mrsw(MultiReaderSingleWriter *mrsw)
{
	/* Releasing a shared hold that was never taken would corrupt the lock */
	if (InterlockedDecrement(&mrsw->read_count) < 0) {
		InterlockedIncrement(&mrsw->read_count);
		ltfsmsg(LTFS_ERR, "17186E");
		return;
	}
	ReleaseSRWLockShared(&mrsw->lock);
}

static inline void
release_mrsw(MultiReaderSingleWriter *mrsw)
{
	if (mrsw->writer) {
		/* If there is a writer, and we hold a lock, we must be the writer. */
		releasewrite_mrsw(mrsw);
	} else {
		releaseread_mrsw(mrsw);
	}
}

/* Downgrades a write lock to a read lock */
static inline void
writetoread_mrsw(MultiReaderSingleWriter *mrsw)
{
	mrsw->writer = 0;
	ReleaseSRWLockExclusive(&mrsw->lock);
	/* Only readers already past the gate can take the lock here; writers wait at the gate */
	AcquireSRWLockShared(&mrsw->lock);
	InterlockedIncrement(&mrsw->read_count);
	ReleaseSRWLockExclusive(&mrsw->gate);
}

#ifdef __cplusplus
}
#endif

#endif /* __LTFS_LOCKING_H__ */
