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
** FILE NAME:       xml.h
**
** DESCRIPTION:     Prototypes for XML read/write functions.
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
**
**  (C) Copyright 2015 - 2017 Hewlett Packard Enterprise Development LP
**  10/13/17 Added support for SNIA 2.4
**
*************************************************************************************
*/

#ifndef __xml_h
#define __xml_h

#include "engine/ltfs.h"

/*
 * XML reading and writing (xml_common.c), on the XmlLite parser built into Windows.
 * Names and values are UTF-8.
 */

/* Node types, numbered as the XML reader reports them */
#define XML_NODE_ELEMENT      1
#define XML_NODE_TEXT         3
#define XML_NODE_CDATA        4
#define XML_NODE_WHITESPACE  13
#define XML_NODE_END_ELEMENT 15

/* Callbacks that feed the reader and take the writer's output. Each returns the byte count
 * (0 at the end of input), or a negative value on error. */
typedef int (*xml_read_fn)(void *ctx, char *buf, int len);
typedef int (*xml_write_fn)(void *ctx, const char *buf, int len);

struct xml_reader;
struct xml_reader *xml_reader_open(xml_read_fn read, void *ctx);
struct xml_reader *xml_reader_open_memory(const char *buf, size_t size);
void xml_reader_close(struct xml_reader *reader);
/* Advance to the next node: 1 on success, 0 at the end of the document, -1 on error */
int xml_reader_next(struct xml_reader *reader);
int xml_reader_type(struct xml_reader *reader);
/* Current node name; stays valid until the reader is closed */
const char *xml_reader_name(struct xml_reader *reader);
/* Current node value or attribute; valid until the next call on the reader */
const char *xml_reader_value(struct xml_reader *reader);
const char *xml_reader_attribute(struct xml_reader *reader, const char *name);
bool xml_reader_is_empty(struct xml_reader *reader);
int xml_reader_depth(struct xml_reader *reader);
/* Encoding the document declares, or NULL if it has no XML declaration */
const char *xml_reader_encoding(struct xml_reader *reader);
/* Markup of the current element and its contents, newly allocated. Leaves the reader on the
 * element's end. */
char *xml_reader_outer_xml(struct xml_reader *reader);

struct xml_writer;
struct xml_writer *xml_writer_open(xml_write_fn write, void *ctx, bool indent);
/* Flush and free the writer. Returns a negative value if any output could not be written. */
int xml_writer_close(struct xml_writer *writer);
int xml_start_document(struct xml_writer *writer);
int xml_end_document(struct xml_writer *writer);
int xml_start_element(struct xml_writer *writer, const char *name);
int xml_end_element(struct xml_writer *writer);
int xml_write_element(struct xml_writer *writer, const char *name, const char *value);
int xml_write_format_element(struct xml_writer *writer, const char *name, const char *fmt, ...);
int xml_write_attribute(struct xml_writer *writer, const char *name, const char *value);
int xml_write_string(struct xml_writer *writer, const char *text);
int xml_write_raw(struct xml_writer *writer, const char *xml);

/* Output collected in memory: an xml_write_fn for a struct xml_buffer */
struct xml_buffer {
	char *data;
	size_t len, cap;
};
int xml_buffer_write(void *ctx, const char *buf, int len);

/* Time format in the XML file. be sure to change this if the schema changes */
#define XML_TIME_FORMAT "0000-00-00T00:00:00.000000000Z"

/**
 * State for writing XML directly to tape, one block at a time.
 */
struct xml_output_tape {
	struct device_data *device; /**< Tape device data to out */
	char *buf;                  /**< 1-block output buffer. */
	uint32_t buf_size;          /**< Output buffer size. */
	uint32_t buf_used;          /**< Current output buffer usage. */
	bool is_index_part;         /**< Writing to the index partition (to tell which partition failed) */
};
int xml_output_tape_write_callback(void *context, const char *buffer, int len);
int xml_output_tape_flush(struct xml_output_tape *ctx);

/* value formatter */
int xml_format_time(struct ltfs_timespec t, char** out);

/*
 *  Definitions for utility functions for XML reader (xml_reader.c)
 */

/* provide error handling when writing XML tags */
#define xml_mktag(val, retval) \
	do { \
		if ((val) < 0) { \
			ltfsmsg(LTFS_ERR, "17042E", __FUNCTION__); \
			return (retval); \
		} \
	} while (0)

/* standard parser variables */
#define declare_parser_vars(toptag) \
	const char *name = NULL, *value = NULL, *parent_tag = (toptag); \
	int i, type, empty;

#define declare_parser_vars_symlinknode(toptag) \
	const char *name, *value, *parent_tag = (toptag); \
	int type, empty;

#define declare_parser_vars_symlink(toptag) \
	const char *name, *parent_tag = (toptag); \
	int type;

/* parser variables for extent */
#define declare_extent_parser_vars(toptag) \
	const char *name, *parent_tag = (toptag); \
	int type;

/* generate required/optional tag tracking arrays for the parser */
#define declare_tracking_arrays(num_req, num_opt) \
	const int ntags_req = (num_req), ntags_opt = (num_opt); \
	bool have_required_tags[(num_req) + 1] = { 0 }, have_optional_tags[(num_opt) + 1] = { 0 }; \
	(void)ntags_opt;

/* grab the next tag inside the given tag. It breaks if the end of the given tag is detected.
 * NOTE: in order for break to work correctly, this macro is not wrapped in a do { ... } while (0)
 * loop. So be careful when using it! */
#define get_next_tag() \
	if (xml_next_tag(reader, parent_tag, &name, &type) < 0) \
		return -1; \
	if (type == XML_NODE_END_ELEMENT) \
		break

/* check standard tracking array for required tags which are not present. */
#define check_required_tags() do { \
	for (i=0; i<ntags_req; ++i) { \
		if (! have_required_tags[i]) { \
			ltfsmsg(LTFS_ERR, "17000E", parent_tag); \
			return -1; \
		} \
	} \
} while (0)

/* used for detecting missing and duplicated required tags during parsing */
#define check_required_tag(i) do { \
	if (have_required_tags[i]) { \
		ltfsmsg(LTFS_ERR, "17001E", name); \
		return -1; \
	} \
	have_required_tags[i] = true; \
} while (0)

/* used for detecting missing and duplicated optional tags during parsing */
#define check_optional_tag(i) do { \
	if (have_optional_tags[i]) { \
		ltfsmsg(LTFS_ERR, "17002E", name); \
		return -1; \
	} \
	have_optional_tags[i] = true; \
} while (0)

/* assert that a tag is not empty. this only excludes true empty elements like <element/>. */
#define assert_not_empty() do { \
	empty = xml_reader_is_empty(reader); \
	if (empty) { \
		ltfsmsg(LTFS_ERR, "17004E", name); \
		return -1; \
	} \
} while (0)

/* check whether a tag is empty. */
#define check_empty() do { \
	empty = xml_reader_is_empty(reader); \
} while (0)

/* consume the end of a tag, failing if there's extra content */
#define check_tag_end(tagname) do { \
	if (xml_next_tag(reader, (tagname), &name, &type) < 0 || type != XML_NODE_END_ELEMENT) { \
		ltfsmsg(LTFS_ERR, "17005E", (tagname)); \
		return -1; \
	} \
} while (0)

/* get text from a tag, failing if the tag is empty (like <element/>) or contains
 * the empty string (like <element></element>). if successful, it
 * reads the text into "value". It does not consume the remainder of the tag. */
#define get_tag_text() do { \
	assert_not_empty(); \
	if (xml_scan_text(reader, &value) < 0) \
		return -1; \
	if (strlen(value) == 0) { \
		ltfsmsg(LTFS_ERR, "17004E", name); \
		return -1; \
	} \
} while (0)

/* get text from a tag. if successful, it reads the text into "value".
 * It does not consume the remainder of the tag. */
#define get_tag_text_allow_empty() do { \
	if (xml_scan_text(reader, &value) < 0) \
		return -1; \
} while (0)

/* issue a warning that the tag is unrecognized and will be ignored. */
#define ignore_unrecognized_tag() do { \
	ltfsmsg(LTFS_WARN, "17006W", name, parent_tag); \
	if (xml_skip_tag(reader) < 0) \
		return -1; \
} while (0)

/* store a tag in a list of unrecognized tags, to be written back to tape later */
#define preserve_unrecognized_tag(structure) do { \
	if (xml_save_tag(reader, &(structure)->tag_count, &(structure)->preserved_tags) < 0) \
		return -1; \
} while (0)

/**
 * State for reading XML directly from tape, one block at a time.
 */
struct xml_input_tape {
	struct ltfs_volume *vol;    /**< LTFS volume to read */
	uint64_t current_pos;       /**< Current block position of the drive. */
	uint64_t eod_pos;           /**< EOD position of the current partition. */
	bool saw_small_block;       /**< Have we seen a small block yet? */
	bool saw_file_mark;         /**< If we saw a small blilock, was it a file mark? */
	char *buf;                  /**< 1-block input buffer. */
	uint32_t buf_size;          /**< Input buffer size. */
	uint32_t buf_start;         /**< Offset of first valid byte in input buffer. */
	uint32_t buf_used;          /**< Current input buffer usage. */
};
int xml_input_tape_read_callback(void *context, char *buffer, int len);

/* Generic tag parsers */
int xml_scan_text(struct xml_reader *reader, const char **value);
int xml_next_tag(struct xml_reader *reader, const char *containing_name,
	const char **name, int *type);
int xml_skip_tag(struct xml_reader *reader);
int xml_save_tag(struct xml_reader *reader, size_t *tag_count, unsigned char ***tag_list);
int xml_reader_read(struct xml_reader *reader);

/* Value parsers */
int xml_parse_uuid(char *out_val, const char *val);
// HPE MD 22.09.2017 new function as file / dir names are processed slightly differently from xattr names
int xml_parse_filename(char **out_val, const char *value, int percentencoded);
int xml_parse_xattrname(char **out_val, const char *value, int percentencoded);
int xml_parse_ll(long long *out_val, const char *val);
int xml_parse_ull(unsigned long long *out_val, const char *val);
int xml_parse_xll(unsigned long long *out_val, const char *val);
int xml_parse_bool(bool *out_val, const char *value);
int xml_parse_time(bool msg, const char *fmt_time, struct ltfs_timespec *rawtime);

#endif /* __xml_h */
