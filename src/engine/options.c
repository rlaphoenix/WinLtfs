/*
**  Copyright (C) 2026 rlaphoenix
**
**  This library is free software; you can redistribute it and/or modify it under the terms of
**  the GNU Lesser General Public License as published by the Free Software Foundation,
**  version 2.1 of the License.
**
**  This library is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
**  without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
**  See the GNU Lesser General Public License for more details.
*/

#include <stdlib.h>
#include <string.h>

#include "engine/ltfs_error.h"
#include "engine/options.h"

static int _options_push(struct ltfs_options *opts, const char *start, size_t len)
{
	char **items = realloc(opts->items, (opts->count + 1) * sizeof(char *));
	bool *used;
	char *item, *out;
	size_t i;

	if (! items)
		return -LTFS_NO_MEMORY;
	opts->items = items;
	used = realloc(opts->used, (opts->count + 1) * sizeof(bool));
	if (! used)
		return -LTFS_NO_MEMORY;
	opts->used = used;

	item = out = malloc(len + 1);
	if (! item)
		return -LTFS_NO_MEMORY;
	for (i = 0; i < len; ++i) {
		if (start[i] == '\\' && i + 1 < len && start[i + 1] == ',')
			++i;
		*out++ = start[i];
	}
	*out = '\0';

	opts->items[opts->count] = item;
	opts->used[opts->count] = false;
	++opts->count;
	return 0;
}

int ltfs_options_add(struct ltfs_options *opts, const char *list)
{
	const char *start = list, *p;
	int ret;

	for (p = list; ; ++p) {
		if (*p == '\\' && p[1] == ',') {
			++p;
			continue;
		}
		if (*p && *p != ',')
			continue;
		if (p > start) {
			ret = _options_push(opts, start, (size_t)(p - start));
			if (ret < 0)
				return ret;
		}
		if (! *p)
			return 0;
		start = p + 1;
	}
}

void ltfs_options_free(struct ltfs_options *opts)
{
	size_t i;

	for (i = 0; i < opts->count; ++i)
		free(opts->items[i]);
	free(opts->items);
	free(opts->used);
	memset(opts, 0, sizeof(*opts));
}

const char *ltfs_options_get(struct ltfs_options *opts, const char *name)
{
	size_t len = strlen(name), i;
	const char *value = nullptr;

	if (! opts)
		return nullptr;
	for (i = 0; i < opts->count; ++i) {
		const char *item = opts->items[i];
		if (strncmp(item, name, len) || (item[len] && item[len] != '='))
			continue;
		opts->used[i] = true;
		value = item[len] ? item + len + 1 : item + len;
	}
	return value;
}

const char *ltfs_options_unused(const struct ltfs_options *opts)
{
	size_t i;

	for (i = 0; i < opts->count; ++i)
		if (! opts->used[i])
			return opts->items[i];
	return nullptr;
}

bool ltfs_options_flag(struct ltfs_options *opts, const char *on, const char *off, bool fallback)
{
	size_t i;
	bool value = fallback;

	for (i = 0; i < opts->count; ++i) {
		if (! strcmp(opts->items[i], on))
			value = true;
		else if (! strcmp(opts->items[i], off))
			value = false;
		else
			continue;
		opts->used[i] = true;
	}
	return value;
}
