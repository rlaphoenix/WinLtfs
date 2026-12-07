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
** FILE NAME:       xml_writer.c
**
** DESCRIPTION:     XML writer routines for Indexes and Labels.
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

#include "engine/ltfs.h"
#include "engine/xml_libltfs.h"
#include "engine/fs.h"
#include "engine/tape.h"
#include "engine/pathname.h"
#include "engine/time_internal.h"
#include "engine/base64.h"

int _xml_write_schema(struct xml_writer *writer, const char *creator,
	const struct ltfs_index *idx);
int _xml_write_dirtree(struct xml_writer *writer, struct dentry *dir,
	const struct ltfs_index *idx);
int _xml_write_file(struct xml_writer *writer, const struct dentry *file);
int _xml_write_dentry_times(struct xml_writer *writer, const struct dentry *d);
int _xml_write_xattr(struct xml_writer *writer, const struct dentry *file);

static int _xml_write_label(struct xml_writer *writer, const char *creator,
	tape_partition_t partition, const struct ltfs_label *label)
{
	int ret;
	char *fmt_time;

	ret = xml_start_document(writer);
	if (ret < 0) {
		ltfsmsg(LTFS_ERR, "17044E", ret);
		return -1;
	}

	/* write tags */
	xml_mktag(xml_start_element(writer, "ltfslabel"), -1);
	xml_mktag(xml_write_attribute(writer, "version", LTFS_LABEL_VERSION_STR), -1);
	xml_mktag(xml_write_element(writer, "creator", creator), -1);

	ret = xml_format_time(label->format_time, &fmt_time);
	if (!fmt_time) {
		ltfsmsg(LTFS_ERR, "17045E");
		return -1;
	} else if (ret == LTFS_TIME_OUT_OF_RANGE)
		ltfsmsg(LTFS_WARN, "17223W", "formattime", label->format_time.tv_sec);

	ret = xml_write_element(writer, "formattime", fmt_time);
	free(fmt_time);
	xml_mktag(ret, -1);
	xml_mktag(xml_write_element(writer, "volumeuuid", label->vol_uuid), -1);
	xml_mktag(xml_start_element(writer, "location"), -1);
	xml_mktag(xml_write_format_element(writer, "partition", "%c", label->part_num2id[partition]), -1);
	xml_mktag(xml_end_element(writer), -1);
	xml_mktag(xml_start_element(writer, "partitions"), -1);
	xml_mktag(xml_write_format_element(writer, "index", "%c", label->partid_ip), -1);
	xml_mktag(xml_write_format_element(writer, "data", "%c", label->partid_dp), -1);
	xml_mktag(xml_end_element(writer), -1);
	xml_mktag(xml_write_format_element(writer, "blocksize", "%lu", (unsigned long)label->blocksize), -1);
	xml_mktag(xml_write_element(writer, "compression", label->enable_compression ? "true" : "false"), -1);
	xml_mktag(xml_end_element(writer), -1);

	ret = xml_end_document(writer);
	if (ret < 0) {
		ltfsmsg(LTFS_ERR, "17046E", ret);
		return -1;
	}
	return 0;
}

/**
 * Generate an XML tape label.
 * @param partition the partition number to which the label will be written
 * @param label data structure containing format parameters
 * @param size outputs the length of the label in bytes
 * @return newly allocated label text, or NULL on error
 */
char *xml_make_label(const char *creator, tape_partition_t partition,
	const struct ltfs_label *label, size_t *size)
{
	struct xml_buffer buf = { 0 };
	struct xml_writer *writer;
	int ret;

	CHECK_ARG_NULL(creator, nullptr);
	CHECK_ARG_NULL(label, nullptr);

	writer = xml_writer_open(xml_buffer_write, &buf, true);
	if (!writer) {
		ltfsmsg(LTFS_ERR, "17043E");
		return nullptr;
	}
	ret = _xml_write_label(writer, creator, partition, label);
	if (xml_writer_close(writer) < 0 || ret < 0 || !buf.data) {
		free(buf.data);
		return nullptr;
	}
	*size = buf.len;
	return buf.data;
}

/* Output callback for an index written to a file */
static int _xml_file_write(void *ctx, const char *buf, int len)
{
	DWORD written;

	if (!WriteFile(ctx, buf, (DWORD)len, &written, nullptr) || written != (DWORD)len) {
		ltfsmsg(LTFS_ERR, "17206E", "write", (int)GetLastError(), len);
		return -1;
	}
	return len;
}

/**
 * Generate an XML schema file based on the priv->root directory tree.
 * @param filename output XML file
 * @param priv ltfs private data
 * @return 0 on success or a negative value on error.
 */
int xml_schema_to_file(const char *filename, const char *creator
					   , const char *reason, const struct ltfs_index *idx)
{
	struct xml_writer *writer;
	wchar_t *wname;
	HANDLE file;
	int ret;
	char *alt_creator = nullptr;

	CHECK_ARG_NULL(creator, -LTFS_NULL_ARG);
	CHECK_ARG_NULL(idx, -LTFS_NULL_ARG);
	CHECK_ARG_NULL(filename, -LTFS_NULL_ARG);

	if (reason)
		ltfs_asprintf(&alt_creator, "%s - %s", creator , reason);
	else
		alt_creator = _strdup(creator);
	if (! alt_creator) {
		ltfsmsg(LTFS_ERR, "10001E", "xml_schema_to_file: alt creator string");
		return -1;
	}

	wname = utf8_to_wide(filename);
	file = wname ? CreateFileW(wname, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
		FILE_ATTRIBUTE_NORMAL, nullptr) : INVALID_HANDLE_VALUE;
	free(wname);
	writer = file != INVALID_HANDLE_VALUE ? xml_writer_open(_xml_file_write, file, true) : nullptr;
	if (! writer) {
		ltfsmsg(LTFS_ERR, "17051E", filename);
		if (file != INVALID_HANDLE_VALUE)
			CloseHandle(file);
		free(alt_creator);
		return -1;
	}

	ret = _xml_write_schema(writer, alt_creator, idx);
	if (xml_writer_close(writer) < 0 && ret == 0)
		ret = -1;
	if (ret == 0 && ! FlushFileBuffers(file))
		ret = -1;
	CloseHandle(file);
	if (ret < 0)
		ltfsmsg(LTFS_ERR, "17052E", ret, filename);
	free(alt_creator);

	return ret;
}

/**
 * Generate an XML Index based on the vol->index->root directory tree.
 * The generated data are written directly to the tape with the appropriate blocksize.
 * @param vol LTFS volume.
 * @return 0 on success or a negative value on error.
 */
int xml_schema_to_tape(char *reason, struct ltfs_volume *vol)
{
	int ret;
	uint32_t idx_part;
	struct xml_writer *writer;
	struct xml_output_tape *out_ctx;
	char *creator = nullptr;

	CHECK_ARG_NULL(vol, -LTFS_NULL_ARG);
	CHECK_ARG_NULL(reason, -LTFS_NULL_ARG);

	/* Create output callback context data structure. */
	out_ctx = malloc(sizeof(struct xml_output_tape));
	if (! out_ctx) {
		ltfsmsg(LTFS_ERR, "10001E", "xml_schema_to_tape: output context");
		return -LTFS_NO_MEMORY;
	}
	out_ctx->buf = malloc(vol->label->blocksize);
	if (! out_ctx->buf) {
		ltfsmsg(LTFS_ERR, "10001E", "xml_schema_to_tape: output buffer");
		free(out_ctx);
		return -LTFS_NO_MEMORY;
	}
	out_ctx->buf_size = vol->label->blocksize;
	out_ctx->buf_used = 0;
	out_ctx->device = vol->device;

   idx_part = ltfs_part_id2num(ltfs_ip_id(vol), vol);

   if (idx_part == vol->device->position.partition)
   {
      out_ctx->is_index_part = true;
   }
   else
   {
      out_ctx->is_index_part = false;
   }        
   
	/* Create XML writer. */
	writer = xml_writer_open(xml_output_tape_write_callback, out_ctx, false);
	if (! writer) {
		ltfsmsg(LTFS_ERR, "17054E");
		free(out_ctx->buf);
		free(out_ctx);
		return -1;
	}

	/* Generate the Index. */
	ltfs_asprintf(&creator, "%s - %s", vol->creator, reason);
	if (creator) {
		ret = _xml_write_schema(writer, creator, vol->index);
		if (xml_writer_close(writer) < 0 && ret == 0)
			ret = -1;
		/* The last block only reaches the tape here; a failure means the Index is incomplete */
		if (xml_output_tape_flush(out_ctx) < 0 && ret == 0)
			ret = -1;
		free(out_ctx);
		if (ret < 0)
			ltfsmsg(LTFS_ERR, "17055E", ret);
		free(creator);

		/* Update the creator string */
		if (! vol->index->creator || strcmp(vol->creator, vol->index->creator)) {
			if (vol->index->creator)
				free(vol->index->creator);
			vol->index->creator = _strdup(vol->creator);
			if (! vol->index->creator) {
				ltfsmsg(LTFS_ERR, "10001E", "xml_schema_to_tape: new creator string");
				return -1;
			}
		}
	} else {
		ltfsmsg(LTFS_ERR, "10001E", "xml_schema_to_tape: creator string");
		xml_writer_close(writer);
		free(out_ctx->buf);
		free(out_ctx);
		return -1;
	}

	return ret;
}

/**
 * Generate an XML schema, sending it to a user-provided output (memory or file).
 * Note: this function does very little input validation; any user-provided information
 * must be verified by the caller.
 * @param writer the XML writer to send output to
 * @param priv LTFS data
 * @param pos position on tape where the schema will be written
 * @return 0 on success, negative on failure
 */
int _xml_write_schema(struct xml_writer *writer, const char *creator,
	const struct ltfs_index *idx)
{
	int ret;
	size_t i;
	char *update_time, **name_criteria;

	ret = xml_format_time(idx->mod_time, &update_time);
	if (!update_time)
		return -1;
	else if (ret == LTFS_TIME_OUT_OF_RANGE)
		ltfsmsg(LTFS_WARN, "17224W", "modifytime", idx->mod_time.tv_sec);

	ret = xml_start_document(writer);
	if (ret < 0) {
		ltfsmsg(LTFS_ERR, "17057E", ret);
		free(update_time);
		return -1;
	}

	xml_mktag(xml_start_element(writer, "ltfsindex"), -1);
	xml_mktag(xml_write_attribute(writer, "version",
		LTFS_INDEX_VERSION_STR), -1);
	xml_mktag(xml_write_element(writer, "creator", creator), -1);
	if (idx->commit_message && strlen(idx->commit_message)) {
		xml_mktag(xml_write_format_element(writer, "comment",
			"%s", (idx->commit_message)), -1);
	}
	xml_mktag(xml_write_element(writer, "volumeuuid", idx->vol_uuid), -1);
	xml_mktag(xml_write_format_element(
		writer, "generationnumber", "%u", idx->generation), -1);
	xml_mktag(xml_write_element(writer, "updatetime", update_time), -1);
	xml_mktag(xml_start_element(writer, "location"), -1);
	xml_mktag(xml_write_format_element(
		writer, "partition", "%c", idx->selfptr.partition), -1);
	xml_mktag(xml_write_format_element(
		writer, "startblock", "%"PRIu64, idx->selfptr.block), -1);
	xml_mktag(xml_end_element(writer), -1);
	if (idx->backptr.block) {
		xml_mktag(xml_start_element(writer, "previousgenerationlocation"), -1);
		xml_mktag(xml_write_format_element(
			writer, "partition", "%c", idx->backptr.partition), -1);
		xml_mktag(xml_write_format_element(
			writer, "startblock", "%"PRIu64, idx->backptr.block), -1);
		xml_mktag(xml_end_element(writer), -1);
	}
	xml_mktag(xml_write_element(writer, "allowpolicyupdate",
		(idx->criteria_allow_update ? "true" : "false")), -1);
	if (idx->original_criteria.have_criteria) {
		xml_mktag(xml_start_element(writer, "dataplacementpolicy"), -1);
		xml_mktag(xml_start_element(writer, "indexpartitioncriteria"), -1);
		xml_mktag(xml_write_format_element(writer, "size", "%"PRIu64,
			idx->original_criteria.max_filesize_criteria), -1);
		if (idx->original_criteria.glob_patterns) {
			name_criteria = idx->original_criteria.glob_patterns;
			while (*name_criteria && **name_criteria) {
				xml_mktag(xml_write_element(writer, "name",
					(*name_criteria)), -1);
				++name_criteria;
			}
		}
		xml_mktag(xml_end_element(writer), -1);
		xml_mktag(xml_end_element(writer), -1);
	}

	if (idx->volumelockstate) {
		xml_mktag(xml_write_element(writer, "volumelockstate",
				(idx->volumelockstate)), -1);
	}
	xml_mktag(xml_write_format_element(
		writer, NEXTUID_TAGNAME, "%"PRIu64, idx->uid_number), -1);

	xml_mktag(_xml_write_dirtree(writer, idx->root, idx), -1);

	/* Save unrecognized tags */
	if (idx->tag_count > 0) {
		for (i=0; i<idx->tag_count; ++i) {
			if (xml_write_raw(writer, (const char *)idx->preserved_tags[i]) < 0) {
				ltfsmsg(LTFS_ERR, "17092E", __FUNCTION__);
				return -1;
			}
		}
	}

	xml_mktag(xml_end_element(writer), -1);
	ret = xml_end_document(writer);
	if (ret < 0) {
		ltfsmsg(LTFS_ERR, "17058E", ret);
		return -1;
	}

	free(update_time);
	return 0;
}

/**
 * Write XML tags representing the current directory tree to the given destination.
 * @param writer output pointer
 * @param dir directory to process
 * @param priv LTFS data
 * @return 0 on success or negative on failure
 */
int _xml_write_dirtree(struct xml_writer *writer, struct dentry *dir,
	const struct ltfs_index *idx)
{
	size_t i;
	struct name_list *list_ptr, *list_tmp;

	if (!dir)
		return 0; /* nothing to do */

	/* write standard attributes */
	xml_mktag(xml_start_element(writer, "directory"), -1);
	if (dir == idx->root) {
		if (idx->volume_name) {
			xml_mktag(
				xml_write_element(writer, "name", idx->volume_name),
				-1
				);
		} else {
			xml_mktag(xml_start_element(writer, "name"), -1);
			xml_mktag(xml_end_element(writer), -1);
		}
    }
    else {
        // HPE MD added to support SNIA spec 2.4.0 sect 7.4
        if (dir->percentencoded) {
            xml_mktag(xml_start_element(writer, "name"), -1);
            xml_mktag(
                xml_write_attribute(writer, "percentencoded", "true"),
                -1);
            xml_mktag(xml_write_string(writer, dir->name), -1);
            xml_mktag(xml_end_element(writer), -1);
        }
        else {
            xml_mktag(xml_write_element(writer, "name", dir->name), -1);
        }
    }
	xml_mktag(xml_write_element(
		writer, "readonly", (dir->readonly ? "true" : "false")), -1);
	xml_mktag(_xml_write_dentry_times(writer, dir), -1);
	xml_mktag(xml_write_format_element(
		writer, UID_TAGNAME, "%"PRIu64, dir->uid), -1);

	/* write extended attributes */
	xml_mktag(_xml_write_xattr(writer, dir), -1);

	/* write children */
	xml_mktag(xml_start_element(writer, "contents"), -1);
	/* Sort dentries by UID before generating xml */
	HASH_SORT(dir->child_list, fs_hash_sort_by_uid);

	HASH_ITER(hh, dir->child_list, list_ptr, list_tmp) {
		if (list_ptr->d->isdir)
			xml_mktag(_xml_write_dirtree(writer, list_ptr->d, idx), -1);
		else
			xml_mktag(_xml_write_file(writer, list_ptr->d), -1);
	}

	xml_mktag(xml_end_element(writer), -1);

	/* Save unrecognized tags */
	if (dir->tag_count > 0) {
		for (i=0; i<dir->tag_count; ++i) {
			if (xml_write_raw(writer, (const char *)dir->preserved_tags[i]) < 0) {
				ltfsmsg(LTFS_ERR, "17092E", __FUNCTION__);
				return -1;
			}
		}
	}

	xml_mktag(xml_end_element(writer), -1);
	return 0;
}

/**
 * Write file info to an XML stream.
 * @param writer output pointer
 * @param file the file to write
 * @return 0 on success or -1 on failure
 */
int _xml_write_file(struct xml_writer *writer, const struct dentry *file)
{
	struct extent_info *extent;
	size_t i;

	if (file->isdir) {
		ltfsmsg(LTFS_ERR, "17062E");
		return -1;
	}

	/* write standard attributes */
	xml_mktag(xml_start_element(writer, "file"), -1);
    // HPE MD added to support SNIA spec 2.4.0 sect 7.4 Percent Encoding
    if (file->percentencoded) {
        xml_mktag(xml_start_element(writer, "name"), -1);
        xml_mktag(
            xml_write_attribute(writer, "percentencoded", "true"),
            -1);
        xml_mktag(xml_write_string(writer, file->name), -1);
        xml_mktag(xml_end_element(writer), -1);
    }
    else {
        xml_mktag(xml_write_element(writer, "name", file->name), -1);
    }

	xml_mktag(xml_write_format_element(
		writer, "length", "%"PRIu64, file->size), -1);
	xml_mktag(xml_write_element(
		writer, "readonly", (file->readonly ? "true" : "false")), -1);
	
	// HPE MD 12.10.2017 added to support SNIA spec 2.4.0 sect 9.2.8 openforwrite
    if (file->openforwrite && (!file->isslink))
    {
        xml_mktag(xml_write_element(
            writer, "openforwrite", "true" ), -1);
    }
   
	xml_mktag(_xml_write_dentry_times(writer, file), -1);
	xml_mktag(xml_write_format_element(
		writer, UID_TAGNAME, "%"PRIu64, file->uid), -1);

	/* write extended attributes */
	xml_mktag(_xml_write_xattr(writer, file), -1);

	/* write extents */
    if (file->isslink) {
        xml_mktag(xml_write_element(writer, "symlink", file->target), -1);
    }
	else if (! TAILQ_EMPTY(&file->extentlist)) {
		xml_mktag(xml_start_element(writer, "extentinfo"), -1);
		TAILQ_FOREACH(extent, &file->extentlist, list) {
			xml_mktag(xml_start_element(writer, "extent"), -1);
			xml_mktag(xml_write_format_element(
				writer, "fileoffset", "%"PRIu64, extent->fileoffset), -1);
			xml_mktag(xml_write_format_element(
				writer, "partition", "%c", extent->start.partition), -1);
			xml_mktag(xml_write_format_element(
				writer, "startblock", "%"PRIu64, extent->start.block), -1);
			xml_mktag(xml_write_format_element(
				writer, "byteoffset", "%"PRIu32, extent->byteoffset), -1);
			xml_mktag(xml_write_format_element(
				writer, "bytecount", "%"PRIu64, extent->bytecount), -1);
			xml_mktag(xml_end_element(writer), -1);
		}
		xml_mktag(xml_end_element(writer), -1);
	}

	/* Save unrecognized tags */
	if (file->tag_count > 0) {
		for (i=0; i<file->tag_count; ++i) {
			if (xml_write_raw(writer, (const char *)file->preserved_tags[i]) < 0) {
				ltfsmsg(LTFS_ERR, "17092E", __FUNCTION__);
				return -1;
			}
		}
	}

	xml_mktag(xml_end_element(writer), -1);
	return 0;
}

/**
 * Write time info into an XML stream.
 * @param write output pointer
 * @param d dentry to get times from
 * @return 0 on success or a negative value on error.
 */
int _xml_write_dentry_times(struct xml_writer *writer, const struct dentry *d)
{
	int ret;
	char *mtime;

	ret = xml_format_time(d->creation_time, &mtime);
	if (!mtime)
		return -1;
	else if (ret == LTFS_TIME_OUT_OF_RANGE)
		ltfsmsg(LTFS_WARN, "17225W", "creationtime", d->creation_time.tv_sec);
	xml_mktag(xml_write_element(writer, "creationtime", mtime), -1);
	free(mtime);

	ret = xml_format_time(d->change_time, &mtime);
	if (!mtime)
		return -1;
	else if (ret == LTFS_TIME_OUT_OF_RANGE)
		ltfsmsg(LTFS_WARN, "17225W", "changetime", d->change_time.tv_sec);
	xml_mktag(xml_write_element(writer, "changetime", mtime), -1);
	free(mtime);

	ret = xml_format_time(d->modify_time, &mtime);
	if (!mtime)
		return -1;
	else if (ret == LTFS_TIME_OUT_OF_RANGE)
		ltfsmsg(LTFS_WARN, "17225W", "modifytime", d->modify_time.tv_sec);
	xml_mktag(xml_write_element(writer, "modifytime", mtime), -1);
	free(mtime);

	ret = xml_format_time(d->access_time, &mtime);
	if (!mtime)
		return -1;
	else if (ret == LTFS_TIME_OUT_OF_RANGE)
		ltfsmsg(LTFS_WARN, "17225W", "accesstime", d->access_time.tv_sec);
	xml_mktag(xml_write_element(writer, "accesstime", mtime), -1);
	free(mtime);

	ret = xml_format_time(d->backup_time, &mtime);
	if (!mtime)
		return -1;
	else if (ret == LTFS_TIME_OUT_OF_RANGE)
		ltfsmsg(LTFS_WARN, "17225W", "backuptime", d->backup_time.tv_sec);
	xml_mktag(xml_write_element(writer, "backuptime", mtime), -1);
	free(mtime);

	return 0;
}

/**
 * Write extended attributes from the given file or directory.
 * @param writer output pointer
 * @param file the dentry to take xattrs from
 * @return 0 on success or -1 on failure
 */
int _xml_write_xattr(struct xml_writer *writer, const struct dentry *file)
{
	int ret;
	struct xattr_info *xattr;

	if (! TAILQ_EMPTY(&file->xattrlist)) {
		xml_mktag(xml_start_element(writer, "extendedattributes"), -1);
		TAILQ_FOREACH(xattr, &file->xattrlist, list) {
			xml_mktag(xml_start_element(writer, "xattr"), -1);

                // HPE MD added to support SNIA spec 2.4.0 sect 7.4
                if (xattr->percentencoded) {
                    xml_mktag(xml_start_element(writer, "key"), -1);
                    xml_mktag(
                       xml_write_attribute(writer, "percentencoded", "true"),
                       -1);
                    xml_mktag(xml_write_string(writer, xattr->percent_encoded_key), -1);
                    xml_mktag(xml_end_element(writer), -1);
                }
                else {
                    xml_mktag(xml_write_element(writer, "key", xattr->key), -1);
                }
            
            if (xattr->value) {
				ret = pathname_validate_xattr_value(xattr->value, xattr->size);
				if (ret < 0) {
					ltfsmsg(LTFS_ERR, "17059E", ret);
					return -1;
				} else if (ret > 0) {
					xml_mktag(xml_start_element(writer, "value"), -1);
					xml_mktag(
						xml_write_attribute(writer, "type", "base64"),
						-1);
					char *encoded = base64_encode((const unsigned char *)xattr->value, xattr->size);
					if (! encoded) {
						ltfsmsg(LTFS_ERR, "10001E", __FUNCTION__);
						return -1;
					}
					ret = xml_write_string(writer, encoded);
					free(encoded);
					xml_mktag(ret, -1);
					xml_mktag(xml_end_element(writer), -1);
				} else {
					xml_mktag(xml_write_format_element(
						writer, "value", "%.*s", (int)xattr->size, xattr->value), -1);
				}
			} else { /* write empty value tag */
				xml_mktag(xml_start_element(writer, "value"), -1);
				xml_mktag(xml_end_element(writer), -1);
			}
			xml_mktag(xml_end_element(writer), -1);
		}
		xml_mktag(xml_end_element(writer), -1);
	}

	return 0;
}
