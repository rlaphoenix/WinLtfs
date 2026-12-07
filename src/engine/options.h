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

/* Options given as -o name[=value][,name[=value]...], for the programs and the backends. */

#ifndef __options_h__
#define __options_h__

#include <stdbool.h>

#include "engine/win_util.h"
#include <stddef.h>

struct ltfs_options {
	size_t count;
	char **items;   /**< "name" or "name=value", in the order given */
	bool *used;     /**< Whether something asked for each item */
};

/**
 * Add a comma-separated list of options. A comma inside a value is written as "\,".
 * @return 0 on success or a negative value if out of memory.
 */
LTFS_API int ltfs_options_add(struct ltfs_options *opts, const char *list);

/** Free the options (but not the structure itself). */
LTFS_API void ltfs_options_free(struct ltfs_options *opts);

/**
 * Look up an option and mark it used. When it is given more than once, the last one wins.
 * @return its value ("" for a bare name), or NULL if it was not given.
 */
LTFS_API const char *ltfs_options_get(struct ltfs_options *opts, const char *name);

/**
 * A flag given as a pair of options, such as eject and noeject: the last one given wins.
 * @return true for on, false for off, or fallback if neither was given.
 */
LTFS_API bool ltfs_options_flag(struct ltfs_options *opts, const char *on, const char *off, bool fallback);

/** @return the first option nothing asked for, or NULL if every option was used. */
LTFS_API const char *ltfs_options_unused(const struct ltfs_options *opts);

#endif /* __options_h__ */
