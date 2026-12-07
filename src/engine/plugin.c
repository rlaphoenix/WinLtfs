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
** FILE NAME:       plugin.c
**
** DESCRIPTION:     Provides functions for working with libltfs plugins.
**
** AUTHORS:         Brian Biskeborn
**                  IBM Almaden Research Center
**                  bbiskebo@us.ibm.com
**
**                  Lucas C. Villa Real
**                  IBM Almaden Research Center
**                  lucasvr@us.ibm.com
**
** Copyright (C) 2012 OSR Open Systems Resources, Inc.
** 
************************************************************************************* 
*/

#include "engine/win_util.h"
#include <string.h>

#include "engine/ltfs_error.h"
#include "engine/ltfslogging.h"
#include "engine/plugin.h"
#include "engine/tape.h"
#include "engine/kmi.h"
#include "engine/iosched_ops.h"
#include "engine/kmi_ops.h"

/* The backends built into the engine, by type and name */
static const struct {
	const char *type;
	const char *name;
	void *(*get_ops)(void);
} backends[] = {
	{ "driver",  "ltotape",  (void *(*)(void))ltotape_get_ops },
	{ "driver",  "file",     (void *(*)(void))filedebug_get_ops },
	{ "iosched", "unified",  (void *(*)(void))unified_get_ops },
	{ "iosched", "fcfs",     (void *(*)(void))fcfs_get_ops },
	{ "kmi",     "flatfile", (void *(*)(void))flatfile_get_ops },
	{ "kmi",     "simple",   (void *(*)(void))simple_get_ops },
};

int plugin_load(struct libltfs_plugin *pl, const char *type, const char *name)
{
	size_t i;

	CHECK_ARG_NULL(pl, -LTFS_NULL_ARG);
	CHECK_ARG_NULL(type, -LTFS_NULL_ARG);
	CHECK_ARG_NULL(name, -LTFS_NULL_ARG);

	for (i = 0; i < ARRAYSIZE(backends); ++i) {
		if (! strcmp(backends[i].type, type) && ! _stricmp(backends[i].name, name)) {
			pl->ops = backends[i].get_ops();
			ltfsmsg(LTFS_INFO, "17085I", backends[i].name, type);
			return 0;
		}
	}

	pl->ops = nullptr;
	ltfsmsg(LTFS_ERR, "11260E", type, name);
	return -LTFS_NO_PLUGIN;
}

void plugin_unload(struct libltfs_plugin *pl)
{
	if (pl)
		pl->ops = nullptr;
}

void plugin_usage(const char *progname, const char *type)
{
	size_t i;
	int ret;

	for (i = 0; i < ARRAYSIZE(backends); ++i) {
		if (strcmp(backends[i].type, type))
			continue;
		if (! strcmp(type, "kmi")) {
			ret = kmi_print_help_message(backends[i].get_ops());
			if (ret < 0)
				ltfsmsg(LTFS_ERR, "11316E");
		} else if (! strcmp(backends[i].name, "ltotape"))
			/* The file backend is for testing; only the real drive's options are listed */
			tape_print_help_message(progname, backends[i].get_ops());
	}
}
