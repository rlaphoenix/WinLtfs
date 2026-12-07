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
** FILE NAME:       config_file.h
**
** DESCRIPTION:     Declares the interface for reading LTFS configuration files.
**
** AUTHORS:         Brian Biskeborn
**                  IBM Almaden Research Center
**                  bbiskebo@us.ibm.com
**
**                  Lucas C. Villa Real
**                  IBM Almaden Research Center
**                  lucasvr@us.ibm.com
**
*************************************************************************************
*/

#ifndef __CONFIG_FILE_H__
#define __CONFIG_FILE_H__


#include "engine/win_util.h"
struct config_file;

/**
 * Read LTFS configuration information from the given file.
 * @param path File to read. If NULL, the default file is read if it exists.
 * @param config On success, points to a newly allocated configuration data structure.
 *               Its value is undefined on failure.
 * @return 0 on success or a negative value on error.
 */
LTFS_API int config_file_load(const char *path, struct config_file **config);

/**
 * Free an LTFS configuration structure.
 * @param config Configuration structure to free.
 */
LTFS_API void config_file_free(struct config_file *config);

/**
 * Path of the configuration file read when none is given: %ProgramData%\WinLtfs\ltfs.conf.
 */
LTFS_API const char *config_file_default_path(void);

/**
 * The default backend of a type, from the configuration or else the built-in default.
 * @param type Backend type: driver, iosched or kmi.
 * @param config Configuration data structure to read. May be NULL.
 * @return The default backend name ("none" for no backend), or NULL for an unknown type.
 */
LTFS_API const char *config_file_get_default_plugin(const char *type, struct config_file *config);

/**
 * Get a list of all options of a type found in the configuration file.
 * @param type Option type
 * @param config Configuration structure to search.
 * @return a NULL-terminated list of options on success, or NULL on failure.
 */
LTFS_API char **config_file_get_options(const char *type, struct config_file *config);

#endif /* __CONFIG_FILE_H__ */
