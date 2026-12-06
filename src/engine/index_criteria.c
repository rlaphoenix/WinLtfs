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
** FILE NAME:       index_criteria.c
**
** DESCRIPTION:     Implements routines that deal with the index partition criteria.
**
** AUTHOR:          Lucas C. Villa Real
**                  IBM Almaden Research Center
**                  lucasvr@us.ibm.com
**
*************************************************************************************
**
**  (C) Copyright 2015 - 2017 Hewlett Packard Enterprise Development LP
**  10/13/17 Added support for SNIA 2.4
**
*************************************************************************************
**
** Copyright (C) 2012 OSR Open Systems Resources, Inc.
** 
************************************************************************************* 
*/


#include "engine/ltfs.h"
#include "engine/ltfslogging.h"
#include "engine/index_criteria.h"
#include "engine/pathname.h"

static int _prepare_glob_cache(struct index_criteria *ic);
static bool _glob_match(const wchar_t *pattern, const wchar_t *name);

/**
 * Search for invalid index criteria options in a given string.
 * @param str string containing the user-provided options.
 * @return true if string contains invalid contents, false otherwise
 */
bool index_criteria_contains_invalid_options(const char *str)
{
	const char *options[] = { "name=", "size=", NULL };
	const char *ptr = str;
	bool valid_option;
	bool error = true;
	int i;

	if (! str)
		return !error;
	else if (strlen(str) < 5) {
		ltfsmsg(LTFS_ERR, "11146E", str);
		return error;
	}

	/* Check the beginning of the string */
	for (valid_option = false, i=0; options[i]; ++i)
		if (! _strnicmp(options[i], str, strlen(options[i]))) {
			valid_option = true;
			break;
		}
	if (! valid_option) {
		ltfsmsg(LTFS_ERR, "11146E", str);
		return error;
	}

	/* Check which options come after each separator */
	while (true) {
		ptr = strstr(ptr+1, "/");
		if (! ptr)
			break;
		for (valid_option = false, i=0; options[i]; ++i)
			if (! _strnicmp(options[i], ptr+1, strlen(options[i]))) {
				valid_option = true;
				break;
			}
		if (! valid_option) {
			ltfsmsg(LTFS_ERR, "11146E", ptr+1);
			return error;
		}
	}
	return !error;
}

/**
 * Search for an index criteria option in a given string.
 * @param str string containing the user-provided options
 * @param substr option to look for
 * @param start output pointer to the start of the match
 * @param end output pointer to the end of the match
 * @param error output flag if a syntax error was found while parsing the options
 * @return true on success or false if the option could not be found
 */
bool index_criteria_find_option(const char *str, const char *substr, 
	const char **start, const char **end, bool *error)
{
	const char *str_start = NULL, *str_end = NULL;
	const char *next_start = NULL, *next_end = NULL;
	int substr_len = strlen(substr);
	bool next_error;

	if (strlen(str) < 5)
		return false;

	/* Options are separated by '/': find the first one that starts with substr */
	for (str_start = str; _strnicmp(str_start, substr, substr_len); ++str_start) {
		str_start = strchr(str_start, '/');
		if (! str_start)
			return false;
	}

	/* Find end of option */
	for (str_end=str_start; *str_end; ++str_end) {
		if (*str_end == '/')
			break;
	}

	if (index_criteria_find_option(str_end, substr, &next_start, &next_end, &next_error) == true) {
		ltfsmsg(LTFS_ERR, "11147E", substr);
		*error = true;
		return false;
	}

	*start = str_start;
	*end   = str_end;
	*error = false;
	return true;
}

/**
 * Parse the index criteria size= option
 * @param criteria size= string
 * @param len length of the criteria string
 * @param ic pointer to the index criteria structure
 * @return 0 on success or a negative value on error
 */
int index_criteria_parse_size(const char *criteria, size_t len, struct index_criteria *ic)
{
	int	ret = 0, multiplier = 1;
	char rule[64], last, *ptr;

	/* len counts the option and room for a terminator */
	if (len - strlen("size=") > sizeof(rule)) {
		ltfsmsg(LTFS_ERR, "11151E");
		return -LTFS_POLICY_INVALID;
	}
	snprintf(rule, len - strlen("size="), "%s", criteria + strlen("size="));

	for (ptr=&rule[0]; *ptr; ptr++) {
		if (isalpha(*ptr) && *(ptr+1) && isalpha(*(ptr+1))) {
			ltfsmsg(LTFS_ERR, "11148E");
			return -LTFS_POLICY_INVALID;
		}
	}
	last = (rule[strlen(rule)-1]);

	if (isalpha(last)) {
		if (last == 'k' || last == 'K')
			multiplier = 1024;
		else if (last == 'm' || last == 'M')
			multiplier = 1024 * 1024;
		else if (last == 'g' || last == 'G')
			multiplier = 1024 * 1024 * 1024;
		else {
			ltfsmsg(LTFS_ERR, "11149E", last);
			return -LTFS_POLICY_INVALID;
		}
		rule[strlen(rule)-1] = '\0';
	}

	if (strlen(rule) == 0) {
		ltfsmsg(LTFS_ERR, "11150E");
		return -LTFS_POLICY_INVALID;
	} else if (!isdigit(rule[0])) {
		ltfsmsg(LTFS_ERR, "11151E");
		return -LTFS_POLICY_INVALID;
	}
	ic->max_filesize_criteria = strtoull(rule, NULL, 10) * multiplier;

	return ret;
}

/**
 * Parse the index criteria name= option
 * @param criteria name= string
 * @param len length of the criteria string
 * @param ic pointer to the index criteria structure
 * @return 0 on success or a negative value on error
 */
int index_criteria_parse_name(const char *criteria, size_t len, struct index_criteria *ic)
{
	char *delim, *rule, *rulebuf;
	char **rule_ptr;
	int ret = 0, i = 0, num_names = 0;

	/* len counts the option and room for a terminator */
	rulebuf = malloc(len);
	if (! rulebuf) {
		ltfsmsg(LTFS_ERR, "10001E", __FUNCTION__);
		return -LTFS_NO_MEMORY;
	}
	num_names = 1;
	snprintf(rulebuf, len, "%s", criteria);
	rule = rulebuf;

	/* Count the rules and check for empty ones */
	if (rule[5] == ':') {
		ltfsmsg(LTFS_ERR, "11305E", rule);
		free(rulebuf);
		return -LTFS_POLICY_EMPTY_RULE;
	}
	for (delim=rule+6; *delim; delim++) {
		if (*delim == ':') {
			if (*(delim-1) == ':' || *(delim+1) == '\0') {
				ltfsmsg(LTFS_ERR, "11305E", rule);
				free(rulebuf);
				return -LTFS_POLICY_EMPTY_RULE;
			}
			++num_names;
		}
	}

	ic->glob_patterns = calloc(num_names+1, sizeof(char*));
	if (! ic->glob_patterns) {
		ltfsmsg(LTFS_ERR, "10001E", __FUNCTION__);
		free(rulebuf);
		return -LTFS_NO_MEMORY;
	}

	/* Assign rules to the glob_patterns[] array */
	rule = rule+5;
	for (i=0, delim=rule; *delim; delim++) {
		if (*delim == ':') {
			*delim = '\0';
			ic->glob_patterns[i++] = strdup(rule);
			rule = delim+1;
		} else if (*delim == '/') {
			*delim = '\0';
			ic->glob_patterns[i++] = strdup(rule);
		} else if (*(delim+1) == '\0')
			ic->glob_patterns[i++] = strdup(rule);
	}
	if (i == 0)
		ic->glob_patterns[i++] = strdup(rule);

	/* Validate rules */
	if (ret == 0) {
		rule_ptr = ic->glob_patterns;
		while (*rule_ptr && ret == 0) {
			// HPE MD 22.09.2017 function was changed for SNIA 2.4 extra param 0 
			// will cause function to perform as before.
			ret = pathname_validate_file(*rule_ptr, 0);
			if (ret == -LTFS_INVALID_PATH)
				ltfsmsg(LTFS_ERR, "11302E", *rule_ptr);
			else if (ret == -LTFS_NAMETOOLONG)
				ltfsmsg(LTFS_ERR, "11303E", *rule_ptr);
			else if (ret < 0)
				ltfsmsg(LTFS_ERR, "11304E", ret);
			++rule_ptr;
		}
	}

	free(rulebuf);
	return ret;
}

/**
 * Parse a string containing the index partition criteria, populating the internal
 * members of struct ltfs_volume accordingly.
 * @param filterrules input string containing the desired index partition criteria
 * @param vol LTFS volume
 * @return 0 if parsing the index partition criteria succeeds or a negative value if not.
 */
int index_criteria_parse(const char *filterrules, struct ltfs_volume *vol)
{
	const char *start = NULL, *end = NULL;
	struct index_criteria *ic;
	bool has_name = false, error = false;
	int ret = 0;

	CHECK_ARG_NULL(vol, -LTFS_NULL_ARG);
	if (! filterrules) {
		vol->index->index_criteria.have_criteria = false;
		return 0;
	}

	ic = &vol->index->index_criteria;
	index_criteria_free(ic);
	ic->have_criteria = true;

	/* Sanity checks */
	if (index_criteria_contains_invalid_options(filterrules)) {
		ltfsmsg(LTFS_ERR, "11152E");
		return -LTFS_POLICY_INVALID;
	}

	/* Process name= criteria */
	if (index_criteria_find_option(filterrules, "name=", &start, &end, &error)) {
		ret = index_criteria_parse_name(start, end-start+1, ic);
		if (ret < 0) {
			ltfsmsg(LTFS_ERR, "11153E", ret);
			return ret;
		}
		has_name = true;
	} else if (error) {
		ltfsmsg(LTFS_ERR, "11154E");
		return -LTFS_POLICY_INVALID;
	}

	/* Process size= criteria */
	ic->max_filesize_criteria = 0;
	if (index_criteria_find_option(filterrules, "size=", &start, &end, &error)) {
		ret = index_criteria_parse_size(start, end-start+1, ic);
		if (ret < 0) {
			ltfsmsg(LTFS_ERR, "11155E", ret);
			return ret;
		}
	} else if (error) {
		ltfsmsg(LTFS_ERR, "11156E");
		return -LTFS_POLICY_INVALID;
	} else if (has_name) {
		ltfsmsg(LTFS_ERR, "11157E");
		return -LTFS_POLICY_INVALID;
	}

	return ret;
}

/**
 * Set the override flag. Typically used by mkltfs.
 * @param allow value to set the override flag to
 * @param vol LTFS volume
 * @return 0 on success or a negative value on error.
 */
int index_criteria_set_allow_update(bool allow, struct ltfs_volume *vol)
{
	CHECK_ARG_NULL(vol, -LTFS_NULL_ARG);
	CHECK_ARG_NULL(vol->index, -LTFS_NULL_ARG);

	vol->index->criteria_allow_update = allow;
	return 0;
}

/**
 * Duplicate an index_criteria structure.
 * @param dest_ic destination index criteria
 * @param src_ic Index criteria to duplicate.
 * @return 0 on success or a negative value on error
 */
int index_criteria_dup_rules(struct index_criteria *dest_ic, struct index_criteria *src_ic)
{
	int i, counter = 0;

	CHECK_ARG_NULL(dest_ic, -LTFS_NULL_ARG);
	CHECK_ARG_NULL(src_ic, -LTFS_NULL_ARG);

	index_criteria_free(dest_ic);

	memcpy(dest_ic, src_ic, sizeof(*src_ic));
	dest_ic->glob_cache = NULL; /* regenerate glob cache lazily */
	if (src_ic->have_criteria && src_ic->glob_patterns) {
		while (src_ic->glob_patterns[counter])
			counter++;
		dest_ic->glob_patterns = calloc(counter+1, sizeof(char *));
		if (! dest_ic->glob_patterns) {
			ltfsmsg(LTFS_ERR, "10001E", "index_criteria_dup_rules: glob pattern array");
			return -LTFS_NO_MEMORY;
		}
		for (i=0; i<counter; ++i) {
			dest_ic->glob_patterns[i] = strdup(src_ic->glob_patterns[i]);
			if (! dest_ic->glob_patterns[i]) {
				ltfsmsg(LTFS_ERR, "10001E", "index_criteria_dup_rules: glob pattern");
				while (--i >= 0)
					free(dest_ic->glob_patterns[i]);
				free(dest_ic->glob_patterns);
				return -LTFS_NO_MEMORY;
			}
		}
	}

	return 0;
}

/**
 * Free members from the index_criteria structure.
 * @param ic index criteria
 */
void index_criteria_free(struct index_criteria *ic)
{
	if (! ic) {
		ltfsmsg(LTFS_WARN, "10006W", "ic", __FUNCTION__);
		return;
	} else if (! ic->have_criteria)
		return;

	if (ic->glob_patterns) {
		char **globptr = ic->glob_patterns;
		while (*globptr && **globptr) {
			free(*globptr);
			++globptr;
		}
		free(ic->glob_patterns);
		ic->glob_patterns = NULL;
	}
	if (ic->glob_cache) {
		wchar_t **globptr = ic->glob_cache;
		while (*globptr && **globptr) {
			free(*globptr);
			++globptr;
		}
		free(ic->glob_cache);
		ic->glob_cache = NULL;
	}
	ic->max_filesize_criteria = 0;
	ic->have_criteria = false;
}

/**
 * Return the maximum file size criteria set for the index partition.
 * @param vol LTFS volume
 * @return the maximum file size criteria
 */
size_t index_criteria_get_max_filesize(struct ltfs_volume *vol)
{
	struct index_criteria *ic;

	CHECK_ARG_NULL(vol, 0);
	CHECK_ARG_NULL(vol->index, 0);

	ic = &vol->index->index_criteria;
	if (ic->have_criteria)
		return ic->max_filesize_criteria;
	else
		return 0; /* if no policy specified, don't put anything on the index partition */
}

/**
 * Return the NULL-terminated list of file name criteria for the index partition.
 * @param vol LTFS volume
 * @return the file name criteria for the index partition, which may be NULL if one
 *  was not specified by the user.
 */
const char **index_criteria_get_glob_patterns(struct ltfs_volume *vol)
{
	struct index_criteria *ic;

	CHECK_ARG_NULL(vol, 0);

	ic = &vol->index->index_criteria;
	if (ic->have_criteria)
		return (const char **) ic->glob_patterns;
	else
		return NULL; /* if no policy specified, don't store anything on the index partition */
}


/**
 * Returns true if a given file name matches the criteria set in the index file or false if not.
 *
 * Also, if the maximum file size criteria is 0 and no file name criteria has been set, we
 * simply return false. Finally, if no file name criteria is set then we just return true,
 * meaning that the caching will be performed based on the file size only.
 *
 */
bool index_criteria_match(struct dentry *d, struct ltfs_volume *vol)
{
	int ret;
	struct index_criteria *ic;
	wchar_t **glob_cache;
	int i;
	wchar_t *dname;

	CHECK_ARG_NULL(vol, false);
	CHECK_ARG_NULL(d, false);

	ic = &vol->index->index_criteria;
	if (! ic->have_criteria || ic->max_filesize_criteria == 0) {
		/* Disable writing to the index partition if not bound by a maximum cache size */
		return false;
	} else if (! ic->glob_patterns) {
		/* Criteria is set on file size only */
		return true;
	}

	if (! ic->glob_cache) {
		ret = _prepare_glob_cache(ic);
		if (ret < 0) {
			ltfsmsg(LTFS_ERR, "11158E", ret);
			return false;
		}
	}
	glob_cache = ic->glob_cache;

	/* Prepare the dentry's name for caseless matching. */
	ret = pathname_prepare_caseless(d->name, &dname, false);
	if (ret < 0) {
		ltfsmsg(LTFS_ERR, "11159E", ret);
		return false;
	}

	for (i=0; glob_cache[i]; ++i) {
		if (_glob_match(glob_cache[i], dname)) {
			free(dname);
			return true;
		}
	}

	free(dname);
	return false;
}

/**
 * Prepare a caseless glob cache for the given index criteria. The glob patterns
 * must not be empty. It recomputes the glob cache if there's one already present.
 */
static int _prepare_glob_cache(struct index_criteria *ic)
{
	int i, ret, num_patterns;

	if (ic->glob_cache) {
		wchar_t **globptr = ic->glob_cache;
		while (*globptr && **globptr) {
			free(*globptr);
			++globptr;
		}
		free(ic->glob_cache);
	}

	num_patterns = 0;
	while (ic->glob_patterns[num_patterns])
		++num_patterns;

	ic->glob_cache = calloc(num_patterns + 1, sizeof(wchar_t *));
	if (! ic->glob_cache) {
		ltfsmsg(LTFS_ERR, "10001E", __FUNCTION__);
		return -LTFS_NO_MEMORY;
	}
	for (i=0; ic->glob_patterns[i]; ++i) {
		ret = pathname_prepare_caseless(ic->glob_patterns[i], &ic->glob_cache[i], false);
		if (ret < 0) {
			ltfsmsg(LTFS_ERR, "11160E", ret);
			return ret;
		}
	}

	return 0;
}

/* End of the character at s: one code point and any combining marks after it. */
static const wchar_t *_next_char(const wchar_t *s)
{
	WORD type;

	if (! *s)
		return s;
	s += (IS_HIGH_SURROGATE(s[0]) && IS_LOW_SURROGATE(s[1])) ? 2 : 1;
	while (*s && GetStringTypeW(CT_CTYPE3, s, 1, &type) && (type & C3_NONSPACING))
		++s;
	return s;
}

/**
 * Check whether a name matches a glob pattern ("*" matches any run of characters, "?" any one
 * character). Both are caseless-prepared; a character is a code point with its combining marks.
 */
static bool _glob_match(const wchar_t *p, const wchar_t *s)
{
	const wchar_t *star = NULL, *resume = NULL;

	while (*s) {
		const wchar_t *pn = _next_char(p), *sn = _next_char(s);

		if (*p == L'*' && pn == p + 1) {
			star = p = pn;
			resume = s;
		} else if (*p && ((*p == L'?' && pn == p + 1) ||
				(pn - p == sn - s && ! wmemcmp(p, s, pn - p)))) {
			p = pn;
			s = sn;
		} else if (star) {
			p = star;
			s = resume = _next_char(resume);
		} else
			return false;
	}
	while (*p == L'*')
		++p;
	return ! *p;
}
