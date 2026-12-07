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
** FILE NAME:       config_file.c
**
** DESCRIPTION:     Provides functions for reading the LTFS configuration file.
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

#include "engine/win_util.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "engine/ltfslogging.h"
#include "engine/ltfs_error.h"
#include "engine/config_file.h"
#include "engine/queue.h"

/*
 * Configuration file: one directive per line, '#' starts a comment.
 *   default <type> <name>     default backend for a type (driver, iosched, kmi)
 *   -default <type>           forget an earlier default
 *   option <type> <option>    extra command-line option for a program (e.g. single-drive)
 *   include <file>            read another file; include_noerror tolerates a missing one
 * "plugin" and "-plugin" lines from earlier versions are accepted and ignored: the backends
 * are built into the engine.
 */

struct config_entry {
	TAILQ_ENTRY(config_entry) list;
	char *type;
	char *value;
};

TAILQ_HEAD(config_list, config_entry);

struct config_file {
	struct config_list defaults; /**< Default backends */
	struct config_list options;  /**< Program options */
};

/* Backends used when the configuration names none */
static const char *builtin_defaults[][2] = {
	{ "driver", "ltotape" },
	{ "iosched", "unified" },
	{ "kmi", "none" },
};

const char *config_file_default_path(void)
{
	static char path[MAX_PATH * 3];

	if (! path[0]) {
		wchar_t wide[MAX_PATH];
		if (! ExpandEnvironmentStringsW(L"%ProgramData%\\WinLtfs\\ltfs.conf", wide, MAX_PATH) ||
			! WideCharToMultiByte(CP_UTF8, 0, wide, -1, path, sizeof(path), nullptr, nullptr))
			strcpy_s(path, sizeof(path), "C:\\ProgramData\\WinLtfs\\ltfs.conf");
	}
	return path;
}

static void _config_list_free(struct config_list *l)
{
	struct config_entry *e, *aux;

	TAILQ_FOREACH_SAFE(e, l, list, aux) {
		TAILQ_REMOVE(l, e, list);
		free(e->type);
		free(e->value);
		free(e);
	}
}

static int _config_list_add(struct config_list *l, const char *type, const char *value)
{
	struct config_entry *e = calloc(1, sizeof(*e));

	if (e) {
		e->type = _strdup(type);
		e->value = _strdup(value);
	}
	if (! e || ! e->type || ! e->value) {
		ltfsmsg(LTFS_ERR, "10001E", __FUNCTION__);
		if (e) {
			free(e->type);
			free(e->value);
			free(e);
		}
		return -LTFS_NO_MEMORY;
	}
	TAILQ_INSERT_TAIL(l, e, list);
	return 0;
}

static void _config_list_remove(struct config_list *l, const char *type)
{
	struct config_entry *e, *aux;

	TAILQ_FOREACH_SAFE(e, l, list, aux) {
		if (! strcmp(e->type, type)) {
			TAILQ_REMOVE(l, e, list);
			free(e->type);
			free(e->value);
			free(e);
		}
	}
}

/* Next whitespace-separated word of *p, NUL-terminated in place; NULL if there is none. */
static char *_next_word(char **p)
{
	char *s = *p + strspn(*p, " \t"), *e;

	if (! *s)
		return nullptr;
	e = s + strcspn(s, " \t");
	if (*e)
		*e++ = '\0';
	*p = e;
	return s;
}

/* The rest of the line after skipping leading blanks, or NULL if it is empty. */
static char *_rest(char **p)
{
	char *s = *p + strspn(*p, " \t");

	return *s ? s : nullptr;
}

static int _config_file_parse(const char *path, bool ignore_error, struct config_file *config)
{
	wchar_t *wpath = utf8_to_wide(path);
	FILE *f = nullptr;
	/* On the heap: includes recurse, and each level needs a whole line */
	const size_t line_size = 65536;
	char *line, *p, *directive, *type, *value;
	int ret = 0;

	if (wpath)
		_wfopen_s(&f, wpath, L"rb");
	free(wpath);
	if (! f) {
		if (ignore_error)
			return 0;
		ltfsmsg(LTFS_ERR, "11268E", path, -errno);
		return -LTFS_CONFIG_INVALID;
	}
	line = malloc(line_size);
	if (! line) {
		ltfsmsg(LTFS_ERR, "10001E", __FUNCTION__);
		fclose(f);
		return -LTFS_NO_MEMORY;
	}

	while (ret == 0 && fgets(line, (int)line_size, f)) {
		if (strlen(line) == line_size - 1) {
			ltfsmsg(LTFS_ERR, "11269E");
			ret = -LTFS_CONFIG_INVALID;
			break;
		}

		/* Drop the comment and trailing whitespace */
		p = strchr(line, '#');
		if (p)
			*p = '\0';
		p = line + strlen(line);
		while (p > line && strchr(" \t\r\n", p[-1]))
			--p;
		*p = '\0';

		p = line;
		directive = _next_word(&p);
		if (! directive)
			continue;

		if (! strcmp(directive, "default")) {
			type = _next_word(&p);
			value = _next_word(&p);
			if (! type || ! value || _rest(&p)) {
				ltfsmsg(LTFS_ERR, "11265E");
				ret = -LTFS_CONFIG_INVALID;
			} else {
				_config_list_remove(&config->defaults, type);
				ret = _config_list_add(&config->defaults, type, value);
			}
		} else if (! strcmp(directive, "-default")) {
			type = _next_word(&p);
			if (! type || _rest(&p)) {
				ltfsmsg(LTFS_ERR, "11270E");
				ret = -LTFS_CONFIG_INVALID;
			} else
				_config_list_remove(&config->defaults, type);
		} else if (! strcmp(directive, "option")) {
			type = _next_word(&p);
			value = _rest(&p);
			if (! type || ! value) {
				ltfsmsg(LTFS_ERR, "11272E");
				ret = -LTFS_CONFIG_INVALID;
			} else
				ret = _config_list_add(&config->options, type, value);
		} else if (! strcmp(directive, "include") || ! strcmp(directive, "include_noerror")) {
			value = _rest(&p);
			if (! value) {
				ltfsmsg(LTFS_ERR, "11273E", directive, "include file");
				ret = -LTFS_CONFIG_INVALID;
			} else
				ret = _config_file_parse(value, directive[7] == '_', config);
		} else if (strcmp(directive, "plugin") && strcmp(directive, "-plugin"))
			ltfsmsg(LTFS_WARN, "11276W", directive);
	}

	free(line);
	fclose(f);
	return ret;
}

int config_file_load(const char *path, struct config_file **config)
{
	int ret;

	CHECK_ARG_NULL(config, -LTFS_NULL_ARG);

	*config = calloc(1, sizeof(struct config_file));
	if (! (*config)) {
		ltfsmsg(LTFS_ERR, "10001E", "config_file_load: config structure");
		return -LTFS_NO_MEMORY;
	}
	TAILQ_INIT(&(*config)->defaults);
	TAILQ_INIT(&(*config)->options);

	/* The default file is optional; one named on the command line must exist */
	ret = _config_file_parse(path ? path : config_file_default_path(), ! path, *config);
	if (ret < 0) {
		config_file_free(*config);
		*config = nullptr;
	}
	return ret;
}

void config_file_free(struct config_file *config)
{
	if (config) {
		_config_list_free(&config->defaults);
		_config_list_free(&config->options);
		free(config);
	}
}

const char *config_file_get_default_plugin(const char *type, struct config_file *config)
{
	struct config_entry *entry;
	size_t i;

	CHECK_ARG_NULL(type, nullptr);

	if (config)
		TAILQ_FOREACH(entry, &config->defaults, list)
			if (! strcmp(entry->type, type))
				return entry->value;

	for (i = 0; i < ARRAYSIZE(builtin_defaults); ++i)
		if (! strcmp(builtin_defaults[i][0], type))
			return builtin_defaults[i][1];
	return nullptr;
}

char **config_file_get_options(const char *type, struct config_file *config)
{
	size_t count = 0, pos = 0;
	char **list;
	struct config_entry *entry;

	TAILQ_FOREACH(entry, &config->options, list)
		if (! strcmp(entry->type, type))
			++count;

	list = calloc(count + 1, sizeof(char *));
	if (! list) {
		ltfsmsg(LTFS_ERR, "10001E", "config_file_get_options: pointer list");
		return nullptr;
	}

	TAILQ_FOREACH(entry, &config->options, list) {
		if (! strcmp(entry->type, type)) {
			list[pos] = _strdup(entry->value);
			if (! list[pos]) {
				ltfsmsg(LTFS_ERR, "10001E", "config_file_get_options: list entry");
				while (pos)
					free(list[--pos]);
				free(list);
				return nullptr;
			}
			++pos;
		}
	}

	return list;
}
