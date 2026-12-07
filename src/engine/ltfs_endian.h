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
*/

/*************************************************************************************
 ** FILE NAME:       ltfs_endian.h
 **
 ** DESCRIPTION:     Implements macros for endian conversions.
 **
 ** AUTHORS:         Brian Biskeborn
 **                  IBM Almaden Research Center
 **                  bbiskebo@us.ibm.com
 **
 *************************************************************************************
 */

#ifndef __LTFS_ENDIAN_H__
#define __LTFS_ENDIAN_H__

/*
 * Big-endian loads and stores for on-tape and SCSI fields. Windows is always little-endian,
 * so each is a byte swap; memcpy keeps unaligned buffers well defined and compiles to a
 * single move.
 */
#include <stdint.h>
#include <stdlib.h>  /* _byteswap_ushort, _byteswap_ulong, _byteswap_uint64 */
#include <string.h>

static inline void ltfs_u64tobe(void *dest, uint64_t src)
{
	src = _byteswap_uint64(src);
	memcpy(dest, &src, sizeof(src));
}

static inline void ltfs_u32tobe(void *dest, uint32_t src)
{
	src = _byteswap_ulong(src);
	memcpy(dest, &src, sizeof(src));
}

static inline void ltfs_u16tobe(void *dest, uint16_t src)
{
	src = _byteswap_ushort(src);
	memcpy(dest, &src, sizeof(src));
}

static inline uint64_t ltfs_betou64(const void *buf)
{
	uint64_t v;
	memcpy(&v, buf, sizeof(v));
	return _byteswap_uint64(v);
}

static inline uint32_t ltfs_betou32(const void *buf)
{
	uint32_t v;
	memcpy(&v, buf, sizeof(v));
	return _byteswap_ulong(v);
}

static inline uint16_t ltfs_betou16(const void *buf)
{
	uint16_t v;
	memcpy(&v, buf, sizeof(v));
	return _byteswap_ushort(v);
}

#endif /* __LTFS_ENDIAN_H__ */
