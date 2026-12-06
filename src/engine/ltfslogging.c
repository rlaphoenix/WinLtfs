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

#include "engine/win_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine/ltfslogging.h"
#include "engine/ltfs_thread.h"
#include "engine/ltfs_locking.h"
#include "engine/ltfs_error.h"
#include "engine/queue.h"

/* Some hard-coded message bits. */
#define MSG_PREFIX_TID         "%lx LTFS%s "
#define MSG_PREFIX             "LTFS%s "
#define MSG_NOT_FOUND          L"(no message found)"

#define OUTPUT_BUF_SIZE 4096  /* Output buffer size, should be big enough to hold any message. */

/* Event Log source, registered by the installer with this DLL as its message file. Event IDs
 * 1-3 are errors, warnings and information; each event's text is the whole LTFS message. */
#define EVENT_SOURCE L"WinLtfs"

/*
 * Message catalogs are STRINGTABLE resources (src/messages/<module>.rc) compiled into the
 * engine DLL and each program. Message 11261E is string 11261; internal error messages I<n>
 * and D<n> are strings 40000+n and 50000+n.
 */
struct plugin_bundle {
	TAILQ_ENTRY(plugin_bundle) list;
	HMODULE module;                    /**< Module whose string table holds the messages */
};

extern IMAGE_DOS_HEADER __ImageBase;  /* the engine DLL itself */

int ltfs_log_level = LTFS_INFO;
int ltfs_syslog_level = LTFS_WARN;
bool ltfs_print_thread_id = false;
static bool ltfs_use_syslog = false;
static HANDLE event_log;

/* Loaded message catalogs, most recently loaded first. */
static TAILQ_HEAD(message_struct, plugin_bundle) plugin_bundles;

/* Static output buffers: needed to avoid allocating memory on error. */
static ltfs_mutex_t output_lock;
static char format_buf[OUTPUT_BUF_SIZE];
static char output_buf[OUTPUT_BUF_SIZE];
static wchar_t wide_buf[OUTPUT_BUF_SIZE];
static void *engine_messages;

int ltfsprintf_init(int log_level, bool use_syslog, bool print_thread_id)
{
	int ret;

	ret = ltfs_mutex_init(&output_lock);
	if (ret > 0) {
		fprintf(stderr, "LTFS10002E Could not initialize mutex (%d)\n", ret);
		return -ret;
	}
	TAILQ_INIT(&plugin_bundles);

	/* engine and internal error messages */
	ret = ltfsprintf_load_plugin(&__ImageBase, &engine_messages);
	if (ret < 0) {
		fprintf(stderr, "LTFS11293E Cannot load messages for libltfs (%d)\n", ret);
		ltfsprintf_finish();
		return ret;
	}

	ltfs_log_level = log_level;
	ltfs_use_syslog = use_syslog;
	ltfs_print_thread_id = print_thread_id;
	if (use_syslog)
		event_log = RegisterEventSourceW(NULL, EVENT_SOURCE);

	return 0;
}

/* Shut down the logging and error reporting framework. */
void ltfsprintf_finish()
{
	while (! TAILQ_EMPTY(&plugin_bundles))
		ltfsprintf_unload_plugin(TAILQ_LAST(&plugin_bundles, message_struct));
	if (event_log) {
		DeregisterEventSource(event_log);
		event_log = NULL;
	}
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

/* Write a finished message line to the console, or to stderr when it is redirected. */
static void write_console(const char *text, int len)
{
	HANDLE h = GetStdHandle(STD_ERROR_HANDLE);
	DWORD n, mode;

	if (GetConsoleMode(h, &mode)) {
		/* A console decodes bytes in its own code page, so hand it Unicode instead */
		n = MultiByteToWideChar(CP_UTF8, 0, text, len, wide_buf, OUTPUT_BUF_SIZE - 1);
		wide_buf[n++] = L'\n';
		WriteConsoleW(h, wide_buf, n, &n, NULL);
	} else {
		fwrite(text, 1, len, stderr);
		fputc('\n', stderr);
		fflush(stderr);
	}
}

static void write_event(int level, const char *text, int len)
{
	static const WORD types[] = { EVENTLOG_ERROR_TYPE, EVENTLOG_WARNING_TYPE, EVENTLOG_INFORMATION_TYPE };
	const wchar_t *strings[1] = { wide_buf };
	int n;

	n = MultiByteToWideChar(CP_UTF8, 0, text, len, wide_buf, OUTPUT_BUF_SIZE - 1);
	wide_buf[n] = L'\0';
	ReportEventW(event_log, types[level], 0, (DWORD)level + 1, NULL, 1, 0, strings, NULL);
}

/* Print a formatted message. */
int ltfsmsg_internal(bool print_id, int level, const char *id, ...)
{
	const WCHAR *format = NULL;
	int prefix_len = 0, format_len = 0, out_len;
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

	/* The prefix and the format string become one printf format */
	if (print_id) {
		if (ltfs_print_thread_id)
			prefix_len = sprintf(format_buf, MSG_PREFIX_TID, (unsigned long)ltfs_get_thread_id(), id);
		else
			prefix_len = sprintf(format_buf, MSG_PREFIX, id);
	}
	out_len = WideCharToMultiByte(CP_UTF8, 0, format, format_len, format_buf + prefix_len,
		OUTPUT_BUF_SIZE - prefix_len - 1, NULL, NULL);
	format_buf[prefix_len + out_len] = '\0';

	va_start(argp, id);
	out_len = vsnprintf(output_buf, OUTPUT_BUF_SIZE, format_buf, argp);
	va_end(argp);
	if (out_len < 0 || out_len >= OUTPUT_BUF_SIZE)
		out_len = (int)strlen(output_buf);

	write_console(output_buf, out_len);
	if (event_log && print_id && level <= LTFS_INFO && level <= ltfs_syslog_level)
		write_event(level, output_buf, out_len);

	ltfs_mutex_unlock(&output_lock);
	return 0;
}
