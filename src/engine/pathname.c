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
** FILE NAME:       pathname.c
**
** DESCRIPTION:     Unicode text analysis and processing routines.
**
** AUTHORS:         Brian Biskeborn
**                  IBM Almaden Research Center
**                  bbiskebo@us.ibm.com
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
#include "engine/pathname.h"

/* Next code point of the UTF-8 string s (length len) at *i, or -1 if the sequence is malformed. */
static int32_t utf8_next(const char *str, size_t len, size_t *i)
{
	const unsigned char *s = (const unsigned char *)str;
	uint32_t c = s[(*i)++], min;
	int n;

	if (c < 0x80)
		return (int32_t)c;
	if (c >= 0xC2 && c <= 0xDF) {
		n = 1; c &= 0x1F; min = 0x80;
	} else if (c >= 0xE0 && c <= 0xEF) {
		n = 2; c &= 0x0F; min = 0x800;
	} else if (c >= 0xF0 && c <= 0xF4) {
		n = 3; c &= 0x07; min = 0x10000;
	} else
		return -1;
	while (n--) {
		if (*i >= len || (s[*i] & 0xC0) != 0x80)
			return -1;
		c = (c << 6) | (s[(*i)++] & 0x3F);
	}
	if (c < min || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF))
		return -1;
	return (int32_t)c;
}

/* Normalize a wide string to the given form into a newly allocated buffer. */
static int _pathname_normalize_wide(NORM_FORM form, const wchar_t *src, wchar_t **dest)
{
	int len;

	if (IsNormalizedString(form, src, -1)) {
		*dest = _wcsdup(src);
		return *dest ? 0 : -LTFS_NO_MEMORY;
	}

	/* The first call only estimates the length; retry with what Windows asks for */
	len = NormalizeString(form, src, -1, NULL, 0);
	while (len > 0) {
		*dest = malloc(len * sizeof(wchar_t));
		if (! *dest)
			return -LTFS_NO_MEMORY;
		len = NormalizeString(form, src, -1, *dest, len);
		if (len > 0)
			return 0;
		free(*dest);
		*dest = NULL;
		if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
			break;
		len = -len;
	}
	ltfsmsg(LTFS_ERR, "11238E", GetLastError());
	return -LTFS_UNICODE_ERROR;
}

/* Upper-case a wide string with the casing rules Windows file systems use. */
static int _pathname_foldcase_wide(const wchar_t *src, wchar_t **dest)
{
	int len = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, src, -1, NULL, 0, NULL, NULL, 0);

	if (len <= 0) {
		ltfsmsg(LTFS_ERR, "11236E", GetLastError());
		return -LTFS_UNICODE_ERROR;
	}
	*dest = malloc(len * sizeof(wchar_t));
	if (! *dest)
		return -LTFS_NO_MEMORY;
	LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, src, -1, *dest, len, NULL, NULL, 0);
	return 0;
}

/* Convert UTF-8 to NFC-normalized UTF-8. */
static int _pathname_nfc_utf8(const char *src, char **dest)
{
	wchar_t *wide, *norm;
	int ret;

	wide = utf8_to_wide(src);
	if (! wide) {
		ltfsmsg(LTFS_ERR, "11242E", GetLastError());
		return -LTFS_UNICODE_ERROR;
	}
	ret = _pathname_normalize_wide(NormalizationC, wide, &norm);
	free(wide);
	if (ret < 0)
		return ret;
	*dest = wide_to_utf8(norm);
	free(norm);
	if (! *dest) {
		ltfsmsg(LTFS_ERR, "11244E", GetLastError());
		return -LTFS_UNICODE_ERROR;
	}
	return 0;
}

/**
 * Determine whether a given Unicode code point is valid in XML.
 * @param c Code point to check.
 * @return true if valid.
 */
static bool _pathname_valid_in_xml(int32_t c)
{
	// HPE MD 22.09.2017 Removed character checking for characters that will be percent encoded.
	return c != 0xfffe && c != 0xffff && c != 0;
}

/**
 * Determine whether a given Unicode code point is valid in XML for an
 *  extended attribute value.  Diverged from preceding function because
 *  EA values are encoded using base64 rather than percent encoding used
 *  for EA names (and for directory & file names).  HPE 09-Aug-18
 * @param c Code point to check.
 * @return true if valid, false if the value needs base64 encoding.
 */
static bool _pathname_valid_in_xml_for_xattrvalue(int32_t c)
{
	return ! ((c <= 0x1f && c != 0x09 && c != 0x0a && c != 0x0d) || c == 0xfffe || c == 0xffff);
}

/**
 * Check a pathname for characters that are not allowed in file names.
 * @param name string to check, null-terminated
 * @param allow_slash if true, allow slashes in the string (valid for paths, not for files)
 * @return 0 if name is valid or a negative value on error.
 */
static int _pathname_validate(const char *name, bool allow_slash)
{
	size_t i = 0, len = strlen(name);
	int32_t c;

	while (i < len) {
		c = utf8_next(name, len, &i);
		if (c < 0) {
			ltfsmsg(LTFS_ERR, "11235E");
			return -LTFS_UNICODE_ERROR;
		}
		// HPE MD Removed checking of : as percent encoding should now handle it
		if (! _pathname_valid_in_xml(c) || (! allow_slash && c == '/'))
			return -LTFS_INVALID_PATH;
	}

	return 0;
}

/**
 * Convert a path name to the canonical LTFS form (UTF-8, NFC).
 * @param name file, directory, or xattr name to format
 * @param new_name on success, points to newly allocated buffer containing the
 *                 null-terminated, formatted name.
 * @param validate true to check the name for invalid characters. Also checks the length
 *                 of the name if allow_slash is false.
 * @param allow_slash true if the name is allowed to contain '/'. Ignored if validate is false.
 * @return 0 on success or a negative value on error.
 */
int pathname_format(const char *name, char **new_name, bool validate, bool allow_slash)
{
	int ret;

	CHECK_ARG_NULL(name, -LTFS_NULL_ARG);
	CHECK_ARG_NULL(new_name, -LTFS_NULL_ARG);

	ret = _pathname_nfc_utf8(name, new_name);
	if (ret < 0 || ! validate)
		return ret;

	/* check length of the name unless it's supposed to be a path */
	if (! allow_slash && pathname_strlen(*new_name) > LTFS_FILENAME_MAX)
		ret = -LTFS_NAMETOOLONG;
	else
		ret = _pathname_validate(*new_name, allow_slash);
	if (ret < 0) {
		free(*new_name);
		*new_name = NULL;
	}
	return ret;
}

/**
 * Prepare a name for caseless matching the way Windows matches names: NFC (or NFD) of the
 * name upper-cased with file system casing rules after decomposition.
 * @param name File name to prepare, in UTF-8.
 * @param new_name Outputs the prepared name, as a newly allocated wide string.
 * @param use_nfc True to compose the output (NFC), false to leave it decomposed (NFD).
 * @return 0 on success or a negative value on error.
 */
int pathname_prepare_caseless(const char *name, wchar_t **new_name, bool use_nfc)
{
	wchar_t *wide, *nfd, *upper;
	int ret;

	CHECK_ARG_NULL(name, -LTFS_NULL_ARG);
	CHECK_ARG_NULL(new_name, -LTFS_NULL_ARG);

	wide = utf8_to_wide(name);
	if (! wide) {
		ltfsmsg(LTFS_ERR, "11242E", GetLastError());
		return -LTFS_UNICODE_ERROR;
	}
	ret = _pathname_normalize_wide(NormalizationD, wide, &nfd);
	free(wide);
	if (ret < 0)
		return ret;
	ret = _pathname_foldcase_wide(nfd, &upper);
	free(nfd);
	if (ret < 0)
		return ret;
	ret = _pathname_normalize_wide(use_nfc ? NormalizationC : NormalizationD, upper, new_name);
	free(upper);
	return ret;
}

/**
 * Prepare a name for caseless matching, as UTF-8 suitable for a hash key.
 * @param name File name to prepare, in UTF-8.
 * @param key Outputs the prepared name in a newly allocated buffer.
 * @return 0 on success or a negative value on error.
 */
int pathname_caseless_key(const char *name, char **key)
{
	wchar_t *prepared;
	int ret;

	ret = pathname_prepare_caseless(name, &prepared, true);
	if (ret < 0)
		return ret;
	*key = wide_to_utf8(prepared);
	free(prepared);
	if (! *key) {
		ltfsmsg(LTFS_ERR, "11244E", GetLastError());
		return -LTFS_UNICODE_ERROR;
	}
	return 0;
}

/**
 * Perform caseless matching.
 * @param name1 A file name to be matched.
 * @param name2 A file name to be matched.
 * @param result Outputs matching result.
 * @return 0 on success or a negative value on error.
 */
int pathname_caseless_match(const char *name1, const char *name2, int *result)
{
	int ret;
	wchar_t *dname1, *dname2;

	CHECK_ARG_NULL(name1, -LTFS_NULL_ARG);
	CHECK_ARG_NULL(name2, -LTFS_NULL_ARG);

	if (! (ret=pathname_prepare_caseless(name1, &dname1, true))) {
		if (! (ret=pathname_prepare_caseless(name2, &dname2, true))) {
			*result = wcscmp(dname1, dname2);
			free(dname2);
		}
		free(dname1);
	}

	return ret;
}

/**
 * Normalize a UTF-8 string to NFC.
 * @param name string to normalize, null-terminated
 * @param new_name on success points to a newly allocated buffer containing the normalized string
 * @return 0 on success or a negative value on error.
 */
int pathname_normalize(const char *name, char **new_name)
{
	CHECK_ARG_NULL(name, -LTFS_NULL_ARG);
	CHECK_ARG_NULL(new_name, -LTFS_NULL_ARG);

	return _pathname_nfc_utf8(name, new_name);
}

/**
 * Validate a file name.
 * @return 0 on success or a negative value on error.
 */
// HPE MD 22.09.2017 Change made to function to allow larger names when percent encoded.
int pathname_validate_file(const char *name, int percentencoded)
{
	CHECK_ARG_NULL(name, -LTFS_NULL_ARG);

	if (pathname_strlen(name) > ( LTFS_FILENAME_MAX + ( 2 * LTFS_FILENAME_MAX * percentencoded ) ) )
		return -LTFS_NAMETOOLONG;
	return _pathname_validate(name, false);
}

/**
 * Validate an extended attribute name. Names must conform to the same contraints as file and
 * directory names. Additionally, "ltfs*" names are not valid unless they are recognized by
 * this implementation.
 * @param name Name to validate.
 * HPE MD 21.09.2017 SNIA 2.4 allows / to be used in xattr names and as such no longer conform to
 * the same constraints as file and directory names.
 */
int pathname_validate_xattr_name(const char *name, int percentencoded)
{
	CHECK_ARG_NULL(name, -LTFS_NULL_ARG);

	if (pathname_strlen(name) > ( LTFS_FILENAME_MAX + ( 2 * LTFS_FILENAME_MAX * percentencoded ) ) )
		return -LTFS_NAMETOOLONG;
	return _pathname_validate(name, true);
}

/**
 * Check an xattr value for well-formed, XML-valid UTF-8.
 * @param name String to check.
 * @param size Length of string to check.
 * @return 0 if string can be safely placed in an Index, 1 if it must be base64 encoded, or
 *         a negative value on error.
 */
int pathname_validate_xattr_value(const char *name, size_t size)
{
	size_t i = 0;
	int32_t c;

	CHECK_ARG_NULL(name, -LTFS_NULL_ARG);

	while (i < size) {
		c = utf8_next(name, size, &i);
		if (c < 0 || ! _pathname_valid_in_xml_for_xattrvalue(c))
			return 1;
	}

	return 0;
}

/**
 * Count the code points in a null-terminated UTF-8 string.
 * Note: this function assumes the input string is well-formed UTF-8!
 * @return number of code points on success or a negative value on error.
 */
int pathname_strlen(const char *name)
{
	const char *tmp = name;
	int ret = 0;

	CHECK_ARG_NULL(name, -LTFS_NULL_ARG);

	while (*tmp) {
		if (! (*tmp & 0x80) || (*tmp & 0xC0) == 0xC0)
			++ret;
		++tmp;
	}
	return ret;
}
