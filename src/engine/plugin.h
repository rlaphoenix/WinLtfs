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
** FILE NAME:       plugin.h
**
** DESCRIPTION:     Declares functions for working with libltfs plugins.
**
** AUTHORS:         Brian Biskeborn
**                  IBM Almaden Research Center
**                  bbiskebo@us.ibm.com
**
*************************************************************************************
*/

#ifndef __PLUGIN_H__
#define __PLUGIN_H__


#include "engine/win_util.h"
/* A backend built into the engine: a tape driver, I/O scheduler or key manager */
struct libltfs_plugin {
	void *ops;         /**< Pointer to the backend's function list */
};

/**
 * Look up a backend by type and name.
 * @param pl Plugin structure to populate.
 * @param type Backend type: "driver", "iosched" or "kmi".
 * @param name The name of the backend, such as "ltotape".
 * @return 0 on success or a negative value if there is no such backend.
 */
LTFS_API int plugin_load(struct libltfs_plugin *pl, const char *type, const char *name);

/**
 * Release a backend found with @plugin_load.
 * @param pl Plugin to release.
 */
LTFS_API void plugin_unload(struct libltfs_plugin *pl);

/**
 * Show the options of the backends of a type.
 * @param type Backend type: "kmi" or "driver".
 */
LTFS_API void plugin_usage(const char *progname, const char *type);

#endif /* __PLUGIN_H__ */
