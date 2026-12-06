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
 ** FILE NAME:       ltfslogging.c
 **
 ** DESCRIPTION:     Routines for logging via syslog and stderr. (LTFS messages)
 **
 ** AUTHORS:         Brian Biskeborn
 **                  IBM Almaden Research Center
 **                  bbiskebo@us.ibm.com
 **
 *************************************************************************************
 */

#include "arch/win/win_util.h"
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <errno.h>

#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include "arch/win/winlog.h"

#include "libltfs/ltfslogging.h"
#include "libltfs/ltfs_thread.h"
#include "libltfs/ltfs_locking.h"
#include "libltfs/ltfs_error.h"
#include "queue.h"

/* Some hard-coded message bits. */
#define MSG_PREFIX_TID         "%lx LTFS%s "
#define MSG_PREFIX             "LTFS%s "
#define MSG_FALLBACK           "(could not generate message)"
#define MSG_NOT_FOUND          L"(no message found)"
#define MSG_OVERFLOW           L"(message too long)"

#define OUTPUT_BUF_SIZE 4096  /* Output buffer size, should be big enough to hold any message. */

/*
 * Message catalogs are STRINGTABLE resources (messages/<module>.rc) compiled into libltfs.dll,
 * each program and each plugin. Message 11261E is string 11261; internal error messages I<n>
 * and D<n> are strings 40000+n and 50000+n.
 */
struct plugin_bundle {
	TAILQ_ENTRY(plugin_bundle) list;
	HMODULE module;                    /**< Module whose string table holds the messages */
};

/* Syslog levels corresponding to the LTFS logging levels defined in libltfs/ltfslogging.h. */
static int syslog_levels[] = {
	LOG_ERR,      /* LTFS_ERR    */
	LOG_WARNING,  /* LTFS_WARN   */
	LOG_INFO,     /* LTFS_INFO   */
	LOG_DEBUG,    /* LTFS_DEBUG  */
	LOG_DEBUG,    /* LTFS_DEBUG1 */
	LOG_DEBUG,    /* LTFS_DEBUG2 */
	LOG_DEBUG,    /* LTFS_DEBUG3 */
	LOG_DEBUG,    /* LTFS_TRACE  */
};

extern IMAGE_DOS_HEADER __ImageBase;  /* libltfs.dll itself */

int ltfs_log_level = LTFS_INFO;
int ltfs_syslog_level = LTFS_INFO;
bool ltfs_print_thread_id = false;
static bool ltfs_use_syslog = false;

/* Loaded message catalogs, most recently loaded first. */
static TAILQ_HEAD(message_struct, plugin_bundle) plugin_bundles;

/* Static output buffer: needed to avoid allocating memory on error. */
static ltfs_mutex_t output_lock;
static char output_buf[OUTPUT_BUF_SIZE];
static char msg_buf[OUTPUT_BUF_SIZE * 2];

int ltfsprintf_init(int log_level, bool use_syslog, bool print_thread_id)
{
	int ret;
	void *messages;

	ret = ltfs_mutex_init(&output_lock);
	if (ret > 0) {
		fprintf(stderr, "LTFS10002E Could not initialize mutex (%d)\n", ret);
		return -ret;
	}
	TAILQ_INIT(&plugin_bundles);

	/* libltfs and internal error messages */
	ret = ltfsprintf_load_plugin(&__ImageBase, &messages);
	if (ret < 0) {
		fprintf(stderr, "LTFS11293E Cannot load messages for libltfs (%d)\n", ret);
		ltfsprintf_finish();
		return ret;
	}

	ltfs_log_level = log_level;
	ltfs_use_syslog = use_syslog;
	ltfs_print_thread_id = print_thread_id;

	return 0;
}

/* Shut down the logging and error reporting framework. */
void ltfsprintf_finish()
{
	while (! TAILQ_EMPTY(&plugin_bundles))
		ltfsprintf_unload_plugin(TAILQ_LAST(&plugin_bundles, message_struct));
	ltfs_mutex_destroy(&output_lock);
}

/* Update ltfs_log_level */
int ltfsprintf_set_log_level(int log_level)
{
	if (log_level < LTFS_ERR) {
		fprintf(stderr, "LTFS11318W Unknown log level (%d), forced the level to (%d)\n", log_level, LTFS_ERR);
		log_level = LTFS_ERR;
	}
	else if (log_level > LTFS_TRACE) {
		fprintf(stderr, "LTFS11318W Unknown log level (%d), forced the level to (%d)\n", log_level, LTFS_TRACE);
		log_level = LTFS_TRACE;
	}
	else {
		ltfs_log_level = log_level;
	}
	return 0;
}

int ltfsprintf_load_plugin(void *module, void **messages)
{
	struct plugin_bundle *pl;

	CHECK_ARG_NULL(module, -LTFS_NULL_ARG);
	CHECK_ARG_NULL(messages, -LTFS_NULL_ARG);

	pl = calloc(1, sizeof(struct plugin_bundle));
	if (! pl) {
		if (TAILQ_EMPTY(&plugin_bundles))
			fprintf(stderr, "LTFS10001E Memory allocation failed (%s)\n", __FUNCTION__);
		else
			ltfsmsg(LTFS_ERR, "10001E", __FUNCTION__);
		return -LTFS_NO_MEMORY;
	}
	pl->module = module;

	*messages = pl;
	ltfs_mutex_lock(&output_lock);
	TAILQ_INSERT_HEAD(&plugin_bundles, pl, list);
	ltfs_mutex_unlock(&output_lock);
	return 0;
}

void ltfsprintf_unload_plugin(void *handle)
{
	struct plugin_bundle *pl = handle;

	if (pl) {
		ltfs_mutex_lock(&output_lock);
		TAILQ_REMOVE(&plugin_bundles, pl, list);
		ltfs_mutex_unlock(&output_lock);
		free(pl);
	}
}

static UINT message_string_id(const char *id)
{
	switch (id[0]) {
	case 'I':
		return 40000 + atoi(id + 1);
	case 'D':
		return 50000 + atoi(id + 1);
	default:
		return atoi(id);
	}
}

/* Print a formatted message in the current system locale. */
int ltfsmsg_internal(bool print_id, int level, char **msg_out, const char *id, ...)
{
	const WCHAR *format = NULL;
	int prefix_len, format_len = 0, out_len;
	UINT string_id = message_string_id(id);
	va_list argp;
	struct plugin_bundle *entry;

	ltfs_mutex_lock(&output_lock);

	/* A plugin's catalog is searched before the catalogs loaded ahead of it */
	TAILQ_FOREACH(entry, &plugin_bundles, list) {
		format_len = LoadStringW(entry->module, string_id, (LPWSTR)&format, 0);
		if (format_len > 0)
			break;
	}
	if (format_len <= 0) {
		format = MSG_NOT_FOUND;
		format_len = (int)wcslen(format);
	}

	/* Format and print the message string. */
	if (ltfs_print_thread_id)
		prefix_len = print_id ? sprintf(output_buf, MSG_PREFIX_TID, (unsigned long)ltfs_get_thread_id(), id) : 0;
	else
		prefix_len = print_id ? sprintf(output_buf, MSG_PREFIX, id) : 0;
	out_len = WideCharToMultiByte(CP_UTF8, 0, format, format_len, output_buf + prefix_len,
		OUTPUT_BUF_SIZE - prefix_len - 1, NULL, NULL);
	if (out_len == 0)
		out_len = WideCharToMultiByte(CP_UTF8, 0, MSG_OVERFLOW, (int)wcslen(MSG_OVERFLOW),
			output_buf + prefix_len, OUTPUT_BUF_SIZE - prefix_len - 1, NULL, NULL);
	if (out_len == 0) {
		ltfs_mutex_unlock(&output_lock);
		goto internal_error;
	}
	output_buf[prefix_len + out_len] = '\0';

	va_start(argp, id);
	vsyslog(level, output_buf, argp);
	va_end(argp);

	if (msg_out) {
		va_start(argp, id);
		vsprintf(msg_buf, output_buf, argp);
		va_end(argp);
		*msg_out = strdup(msg_buf);
	}

	ltfs_mutex_unlock(&output_lock);

	return 0;

internal_error:
	if (ltfs_print_thread_id)
		fprintf(stderr, MSG_PREFIX_TID MSG_FALLBACK "\n", (unsigned long)ltfs_get_thread_id(), id);
	else
		fprintf(stderr, MSG_PREFIX MSG_FALLBACK "\n", id);

	if (level < LTFS_DEBUG && ltfs_use_syslog) {
		if (ltfs_print_thread_id) {
			if (level <= LTFS_ERR)
				syslog(syslog_levels[LTFS_ERR], MSG_PREFIX_TID MSG_FALLBACK, (unsigned long)ltfs_get_thread_id(), id);
			else if (level >= LTFS_TRACE)
				syslog(syslog_levels[LTFS_TRACE], MSG_PREFIX_TID MSG_FALLBACK, (unsigned long)ltfs_get_thread_id(), id);
			else
				syslog(syslog_levels[level], MSG_PREFIX_TID MSG_FALLBACK, (unsigned long)ltfs_get_thread_id(), id);
		} else {
			if (level <= LTFS_ERR)
				syslog(syslog_levels[LTFS_ERR], MSG_PREFIX MSG_FALLBACK, id);
			else if (level >= LTFS_TRACE)
				syslog(syslog_levels[LTFS_TRACE], MSG_PREFIX MSG_FALLBACK, id);
			else
				syslog(syslog_levels[level], MSG_PREFIX MSG_FALLBACK, id);
		}
	}
	return -1;
}
