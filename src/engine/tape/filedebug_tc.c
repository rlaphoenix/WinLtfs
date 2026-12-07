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
** FILE NAME:       tape_drivers/generic/file/filedebug_tc.c
**
** DESCRIPTION:     Implements a file-based tape simulator.
**
** AUTHORS:         Atsushi Abe
**                  IBM Yamato, Japan
**                  PISTE@jp.ibm.com
**
**                  Brian Biskeborn
**                  IBM Almaden Research Center
**                  bbiskebo@us.ibm.com
**
*************************************************************************************
*/
#include "engine/win_util.h"

#include <stdlib.h>
#include <stdio.h>
#include <inttypes.h>
#include <errno.h>
#include <string.h>
#include <stddef.h>

#include "engine/options.h"

#include "engine/ltfslogging.h"
#include "engine/ltfs_endian.h"
#include "engine/tape_ops.h"
#include "engine/ltfs.h"        /* mam_lockval, used by the tape_ops signatures */
#include "engine/ltfs_error.h"
#include "engine/kmi/key_format_ltfs.h"

/* Default directory where the emulated tape contents go to */
const char *filedebug_default_device = "c:\\tmp\\ltfs\\tape";

#define MAX_PARTITIONS 2
#define KB   (1024)
#define MB   (KB * 1024)
#define GB   (MB * 1024)
#define FILE_DEBUG_MAX_BLOCK_SIZE (4 * MB)

#define MISSING_EOD UINT64_MAX

/* For drive link feature */
#define DRIVE_LIST_DIR    "ltfs"

/**
 * Emulator-specific data structures, used in lieu of a file descriptor
 */
struct filedebug_data {
	bool device_reserved;                /**< True when the device has been successfully reserved */
	bool medium_locked;                  /**< True when preventing medium removal by the user */
	struct tc_position current_position; /**< Current tape position (partition, block) */
	uint32_t max_block_size;             /**< Maximum block size, in bytes */
	char *filename;                      /**< File contains the pointer to directory where blocks reside */
	char *dirbase;                       /**< Base directory for searcing directoty from the pointer */
	char *dirname;                       /**< Directory where blocks reside */
	bool ready;                          /**< Is the "tape" loaded? */
	uint64_t last_block[MAX_PARTITIONS]; /**< Last positions for all partitions */
	uint64_t eod[MAX_PARTITIONS];        /**< Append positions (1 + last block) for all partitions */
	int  partitions;                     /**< Number of available partitions */
	uint64_t write_pass_prev;            /**< Previous write Pass */
	uint64_t write_pass;                 /**< Current write Pass of LTO drive for consistency check*/
	int emulate_readonly;                /**< True to emulate a cartridge in read-only mode */
	unsigned p0_warning;                 /**< Nonzero to provide early warning on partition 0 */
	unsigned p1_warning;                 /**< Nonzero to provide early warning on partition 1 */
	unsigned p0_p_warning;               /**< Nonzero to provide programmable early warning on partition 0 */
	unsigned p1_p_warning;               /**< Nonzero to provide programmable early warning on partition 1 */
	bool key_set;                        /**< True when a data key is set: records are "encrypted" */
	unsigned char dki[DKI_LENGTH];       /**< Set DKi */
	unsigned char next_dki[DKI_LENGTH];  /**< Next block's DKi, from get_keyalias */
	unsigned char dk[DK_LENGTH];         /**< Set data key */
};


/* record suffixes for data block, filemark, EOD indicator */
static const char *rec_suffixes = "RFE";

/* An "encrypted" record R has a K file beside it holding the DKi and data key it was
 * written with; reading it needs that key set, as a drive doing encryption would. */
#define SUFFIX_KEY 'K'
#define SUFFIX_RECORD   (0)
#define SUFFIX_FILEMARK (1)
#define SUFFIX_EOD      (2)

/* local prototypes */
int filedebug_search_eod(struct filedebug_data *state, int partition);
int _filedebug_write_eod(struct filedebug_data *state);
int _filedebug_check_file(const char *fname);
char *_filedebug_make_current_filename(const struct filedebug_data *state, char type);
char *_filedebug_make_filename(const struct filedebug_data *state,
	int part, uint64_t pos, char type);
char *_filedebug_make_attrname(const struct filedebug_data *state, int part, int id);
int _filedebug_remove_current_record(const struct filedebug_data *state);
int _filedebug_remove_record(const struct filedebug_data *state,
	int partition, uint64_t blknum);
int _filedebug_space_fm(struct filedebug_data *state, uint64_t count, bool back);
int _filedebug_space_rec(struct filedebug_data *state, uint64_t count, bool back);
int _get_wp(struct filedebug_data *state, uint64_t *wp);
int _set_wp(struct filedebug_data *state, uint64_t wp);
int filedebug_update_mam_attr(void *device, TC_FORMAT_TYPE format,
	const char *vol_name, unsigned int attribute_id, const char *barcode_name, mam_lockval lockbit);

/* Parse an unsigned option value into *out; leaves *out alone if the option is absent */
static void _filedebug_opt_uint(struct ltfs_options *opts, const char *name, unsigned int *out)
{
	const char *v = ltfs_options_get(opts, name);

	if (v && *v)
		*out = (unsigned int)strtoul(v, nullptr, 10);
}

int filedebug_parse_opts(void *vstate, void *opt_args)
{
	struct filedebug_data *state = (struct filedebug_data *) vstate;
	struct ltfs_options *opts = opt_args;

	if (ltfs_options_get(opts, "file_readonly"))
		state->emulate_readonly = 1;
	_filedebug_opt_uint(opts, "file_p0_warning", &state->p0_warning);
	_filedebug_opt_uint(opts, "file_p1_warning", &state->p1_warning);
	_filedebug_opt_uint(opts, "file_p0_p_warning", &state->p0_p_warning);
	_filedebug_opt_uint(opts, "file_p1_p_warning", &state->p1_p_warning);
	return 0;
}

/*
 * Whole-file helpers: each tape record, file mark and attribute is a small file.
 * Paths are UTF-8.
 */

/* Attributes of a file, or INVALID_FILE_ATTRIBUTES if it does not exist */
static DWORD _fd_attributes(const char *path)
{
	wchar_t *w = utf8_to_wide(path);
	DWORD attr = w ? GetFileAttributesW(w) : INVALID_FILE_ATTRIBUTES;

	free(w);
	return attr;
}

static HANDLE _fd_open(const char *path, DWORD access, DWORD disposition)
{
	wchar_t *w = utf8_to_wide(path);
	HANDLE h = w ? CreateFileW(w, access, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, disposition,
		FILE_ATTRIBUTE_NORMAL, nullptr) : INVALID_HANDLE_VALUE;

	free(w);
	return h;
}

/* Read up to size bytes of a file. Returns the count read, or -1 with GetLastError() set. */
static ptrdiff_t _fd_read_file(const char *path, void *buf, size_t size)
{
	HANDLE h = _fd_open(path, GENERIC_READ, OPEN_EXISTING);
	DWORD n = 0;
	BOOL ok;

	if (h == INVALID_HANDLE_VALUE)
		return -1;
	ok = ReadFile(h, buf, (DWORD)size, &n, nullptr);
	CloseHandle(h);
	return ok ? (ptrdiff_t)n : -1;
}

/* Create or replace a file with the given contents. Returns 0, or -1 with GetLastError() set. */
static int _fd_write_file(const char *path, const void *buf, size_t size)
{
	HANDLE h = _fd_open(path, GENERIC_WRITE, CREATE_ALWAYS);
	DWORD n = 0;
	BOOL ok;

	if (h == INVALID_HANDLE_VALUE)
		return -1;
	ok = size == 0 || (WriteFile(h, buf, (DWORD)size, &n, nullptr) && n == size);
	if (! CloseHandle(h))
		ok = FALSE;
	return ok ? 0 : -1;
}

/* Delete a file. Returns 0 if it is gone (or never existed), -1 otherwise. */
static int _fd_delete(const char *path)
{
	wchar_t *w = utf8_to_wide(path);
	BOOL ok = w && (DeleteFileW(w) || GetLastError() == ERROR_FILE_NOT_FOUND);

	free(w);
	return ok ? 0 : -1;
}

void filedebug_help_message([[maybe_unused]] const char *progname)
{
	ltfsresult("12272I", filedebug_default_device);
}

int filedebug_open(const char *name, void **handle)
{
	struct filedebug_data *state;
	DWORD attr;

	ltfsmsg(LTFS_INFO, "12260I", name);

	CHECK_ARG_NULL(handle, -LTFS_NULL_ARG);
	*handle = nullptr;

	state = (struct filedebug_data *)calloc(1,sizeof(struct filedebug_data));
	if (!state) {
		ltfsmsg(LTFS_ERR, "10001E", "filedebug_open: private data");
		return -EDEV_NO_MEMORY;
	}

	/* check name is file or dir */
	attr = _fd_attributes(name);
	if (attr != INVALID_FILE_ATTRIBUTES && ! (attr & FILE_ATTRIBUTE_DIRECTORY)) {
		char *slash;

		ltfsmsg(LTFS_INFO, "12259I", name);
		/* Run on file mode: the file names the cartridge directory, relative to its own */
		state->filename = _strdup(name);
		state->dirbase = _strdup(name);
		if (!state->filename || !state->dirbase) {
			ltfsmsg(LTFS_ERR, "10001E", "filedebug_open: filename");
			free(state->filename);
			free(state->dirbase);
			free(state);
			return -EDEV_NO_MEMORY;
		}
		slash = strrchr(state->dirbase, '/');
		if (! slash || (strrchr(state->dirbase, '\\') > slash))
			slash = strrchr(state->dirbase, '\\');
		if (slash)
			*slash = '\0';
		else {
			free(state->dirbase);
			state->dirbase = _strdup(".");
			if (! state->dirbase) {
				ltfsmsg(LTFS_ERR, "10001E", "filedebug_open: dirbase");
				free(state->filename);
				free(state);
				return -EDEV_NO_MEMORY;
			}
		}
	} else {
		/* make sure directory exists */
		ltfsmsg(LTFS_INFO, "12258I", name);
		if (attr == INVALID_FILE_ATTRIBUTES) {
			ltfsmsg(LTFS_ERR, "12270E", name);
			free(state);
			return -LTFS_INVALID_SRC_PATH;
		}

		state->dirname = _strdup(name);
		if (!state->dirname) {
			ltfsmsg(LTFS_ERR, "10001E", "filedebug_open: dirname");
			free(state);
			return -EDEV_NO_MEMORY;
		}
	}

	state->ready = false;
	state->max_block_size = 16*1024*1024;
	*handle = (void *) state;
	return 0;
}

int filedebug_reopen([[maybe_unused]] const char *name, [[maybe_unused]] void *vstate)
{
	/* Do nothing */
	return 0;
}

int filedebug_close(void *vstate)
{
	struct filedebug_data *state = (struct filedebug_data *)vstate;

	if (state) {
		if (state->filename)
			free(state->filename);
		if (state->dirbase)
			free(state->dirbase);
		if (state->dirname)
			free(state->dirname);
		free(state);
	}

	return 0;
}

int filedebug_close_raw([[maybe_unused]] void *vstate)
{
	return 0;
}

int filedebug_is_connected([[maybe_unused]] const char *devname)
{
	return 0;
}

int filedebug_inquiry([[maybe_unused]] void *vstate, struct tc_inq *inq)
{
	memset(inq, 0, sizeof(struct tc_inq));
	return DEVICE_GOOD;
}



int filedebug_test_unit_ready(void *vstate)
{
	struct filedebug_data *state = (struct filedebug_data *)vstate;
	if (!state->ready)
		return -EDEV_NEED_INITIALIZE;
	return DEVICE_GOOD;
}

int filedebug_read(void *vstate, char *buf, size_t count, struct tc_position *pos,
	[[maybe_unused]] const bool unusual_size)
{
	struct filedebug_data *state = (struct filedebug_data *)vstate;
	char *fname;
	size_t fname_len;
	int ret;
	ptrdiff_t bytes_read;

	ltfsmsg(LTFS_DEBUG, "12161D", count, state->current_position.partition,
		(unsigned long long)state->current_position.block,
		(unsigned long long)state->current_position.filemarks);

	if (!state->ready) {
		ltfsmsg(LTFS_ERR, "12162E");
		return -EDEV_NOT_READY;
	}

	/* check for EOD (reading is an error) */
	if (state->eod[state->current_position.partition] == state->current_position.block) {
		return -EDEV_EOD_DETECTED;
	}

	fname = _filedebug_make_current_filename(state, rec_suffixes[SUFFIX_EOD]);
	if (!fname)
		return -EDEV_NO_MEMORY;
	fname_len = strlen(fname);

	ret = _filedebug_check_file(fname);
	if (ret < 0) {
		free(fname);
		return ret;
	}
	if (ret > 0) {
		ltfsmsg(LTFS_ERR, "12163E");
		free(fname);
		return -EDEV_EOD_NOT_FOUND;
	}

	/* check for filemark (reading returns 0 bytes and advances the position) */
	fname[fname_len - 1] = rec_suffixes[SUFFIX_FILEMARK];
	ret = _filedebug_check_file(fname);
	if (ret < 0) {
		ltfsmsg(LTFS_ERR, "12164E", ret);
		free(fname);
		return ret;
	}
	if (ret > 0) {
		free(fname);
		++state->current_position.block;
		++state->current_position.filemarks;
		pos->block = state->current_position.block;
		pos->filemarks = state->current_position.filemarks;
		return 0;
	}

	/* check for record */
	fname[fname_len - 1] = rec_suffixes[SUFFIX_RECORD];
	ret = _filedebug_check_file(fname);
	if (ret < 0) {
		ltfsmsg(LTFS_ERR, "12165E", ret);
		free(fname);
		return ret;
	}
	if (ret > 0) {
		unsigned char kad[DKI_LENGTH + DK_LENGTH];
		fname[fname_len - 1] = SUFFIX_KEY;
		bytes_read = _fd_read_file(fname, kad, sizeof(kad));
		if (bytes_read >= 0) {
			if (bytes_read != (ptrdiff_t)sizeof(kad) || !state->key_set ||
				memcmp(kad + DKI_LENGTH, state->dk, DK_LENGTH)) {
				free(fname);
				return -EDEV_CRYPTO_ERROR;
			}
		}
		fname[fname_len - 1] = rec_suffixes[SUFFIX_RECORD];

		bytes_read = _fd_read_file(fname, buf, count);
		free(fname);
		if (bytes_read < 0) {
			ltfsmsg(LTFS_ERR, "12167E", (int)GetLastError());
			return -EDEV_RW_PERM;
		}

		++state->current_position.block;
		pos->block = state->current_position.block;

		ltfsmsg(LTFS_DEBUG, "12169D", bytes_read);
		return (int)bytes_read;
	}

	/* couldn't find any records?! something is corrupted */
	ltfsmsg(LTFS_ERR, "12170E");
	free(fname);
	return -EDEV_RW_PERM;
}

int filedebug_write(void *vstate, const char *buf, size_t count, struct tc_position *pos)
{
	int rc = -1;
	struct filedebug_data *state = (struct filedebug_data *)vstate;
	char *fname;

	ltfsmsg(LTFS_DEBUG, "12171D", count, state->current_position.partition,
		(unsigned long long)state->current_position.block,
		(unsigned long long)state->current_position.filemarks);

	if (!state->ready) {
		ltfsmsg(LTFS_ERR, "12172E");
		rc = -EDEV_NOT_READY;
		return rc;
	}

	if (! buf && count > 0) {
		ltfsmsg(LTFS_ERR, "12173E");
		rc = -EDEV_INVALID_ARG;
		return rc;
	} else if (count == 0) {
		rc = 0; /* nothing to do */
		return rc;
	}

	if (count > (size_t)state->max_block_size) {
		ltfsmsg(LTFS_ERR, "12174E", count, (size_t)state->max_block_size);
		rc = -EDEV_INVALID_ARG;
		return rc;
	}

	/* clean up old records at this position */
	rc = _filedebug_remove_current_record(state);
	if (rc < 0) {
		ltfsmsg(LTFS_ERR, "12175E", rc);
		return rc;
	}

	/* Increment Write Pass for consistency check */
	if(state->write_pass_prev == state->write_pass){
		rc = _set_wp(vstate, ++(state->write_pass));
		if (rc < 0) {
			ltfsmsg(LTFS_ERR, "12176E", rc);
			return rc;
		}
	}

	/* create the file */
	fname = _filedebug_make_current_filename(state, rec_suffixes[SUFFIX_RECORD]);
	if (!fname) {
		ltfsmsg(LTFS_ERR, "12177E");
		rc = -EDEV_NO_MEMORY;
		return rc;
	}
	if (_fd_write_file(fname, buf, count) < 0) {
		ltfsmsg(LTFS_ERR, "12178E", fname, (int)GetLastError());
		free(fname);
		return -EDEV_RW_PERM;
	}
	free(fname);

	if (state->key_set) {
		fname = _filedebug_make_current_filename(state, SUFFIX_KEY);
		if (!fname)
			return -EDEV_NO_MEMORY;
		unsigned char kad[DKI_LENGTH + DK_LENGTH];

		memcpy(kad, state->dki, DKI_LENGTH);
		memcpy(kad + DKI_LENGTH, state->dk, DK_LENGTH);
		rc = _fd_write_file(fname, kad, sizeof(kad));
		free(fname);
		if (rc < 0)
			return -EDEV_RW_PERM;
	}

	/* clean up old records */
	++state->current_position.block;
	pos->block = state->current_position.block;

	rc = _filedebug_write_eod(state);
	if (rc < 0) {
		ltfsmsg(LTFS_ERR, "12181E", rc);
		return rc;
	}

	rc = (int)count;
	if (state->p0_warning && state->current_position.partition == 0 &&
		state->current_position.block >= state->p0_warning)
		pos->early_warning = true;
	else if (state->p1_warning && state->current_position.partition == 1 &&
		state->current_position.block >= state->p1_warning)
		pos->early_warning = true;
	/* Programmable early warning is set only when position moves into
	   programmable early warning zone in write() method. */
	if (state->p0_p_warning && state->current_position.partition == 0 &&
		state->current_position.block == state->p0_p_warning)
		pos->programmable_early_warning = true;
	else if (state->p1_p_warning && state->current_position.partition == 1 &&
		state->current_position.block == state->p1_p_warning)
		pos->programmable_early_warning = true;
	return rc;
}

int filedebug_writefm(void *vstate, size_t count, struct tc_position *pos, [[maybe_unused]] bool immed)
{
	int rc = -1;
	struct filedebug_data *state = (struct filedebug_data *)vstate;
	char *fname;
	size_t i;

	ltfsmsg(LTFS_DEBUG, "12182D", count, state->current_position.partition,
		(unsigned long long)state->current_position.block,
		(unsigned long long)state->current_position.filemarks);

	if (!state->ready) {
		ltfsmsg(LTFS_ERR, "12183E");
		rc = -EDEV_NOT_READY;
		return rc;
	}

	/* Do nothing in case of WFM 0 */
	if (count == 0) {
		return DEVICE_GOOD;
	}

	/* Increment Write Pass for consistency check */
	if(state->write_pass_prev == state->write_pass){
		rc = _set_wp(vstate, ++(state->write_pass));
		if (rc < 0) {
			ltfsmsg(LTFS_ERR, "12184E", rc);
			return rc;
		}
	}

	for (i=0; i<count; ++i) {
		rc = _filedebug_remove_current_record(state);
		if (rc < 0) {
			ltfsmsg(LTFS_ERR, "12185E", rc);
			return rc;
		}

		fname = _filedebug_make_current_filename(state, rec_suffixes[SUFFIX_FILEMARK]);
		if (!fname) {
			ltfsmsg(LTFS_ERR, "12186E");
			rc = -EDEV_NO_MEMORY;
			return rc;
		}

		if (_fd_write_file(fname, nullptr, 0) < 0) {
			ltfsmsg(LTFS_ERR, "12187E", fname, (int)GetLastError());
			free(fname);
			return -EDEV_RW_PERM;
		}
		free(fname);

		++state->current_position.block;
		++state->current_position.filemarks;
		pos->block = state->current_position.block;
		pos->filemarks = state->current_position.filemarks;

		rc = _filedebug_write_eod(state);
		if (rc < 0) {
			ltfsmsg(LTFS_ERR, "12189E", rc);
			return rc;
		}
	}

	if (state->p0_warning && state->current_position.partition == 0 &&
		state->current_position.block >= state->p0_warning)
		pos->early_warning = true;
	else if (state->p1_warning && state->current_position.partition == 1 &&
		state->current_position.block >= state->p1_warning)
		pos->early_warning = true;
	if (state->p0_p_warning && state->current_position.partition == 0 &&
		state->current_position.block >= state->p0_p_warning)
		pos->programmable_early_warning = true;
	else if (state->p1_p_warning && state->current_position.partition == 1 &&
		state->current_position.block >= state->p1_p_warning)
		pos->programmable_early_warning = true;
	return rc;
}

int filedebug_rewind(void *vstate, struct tc_position *pos)
{
	struct filedebug_data *state = (struct filedebug_data *)vstate;

	if (!state->ready) {
		ltfsmsg(LTFS_ERR, "12190E");
		return -EDEV_NOT_READY;
	}

	/* Does rewinding reset the partition? */
	state->current_position.block = 0;
	state->current_position.filemarks = 0;
	pos->block = state->current_position.block;
	pos->filemarks = 0;
	pos->early_warning = false;
	pos->programmable_early_warning = false;

	return DEVICE_GOOD;
}

int filedebug_locate(void *vstate, struct tc_position dest, struct tc_position *pos)
{
	int rc = 0;
	struct filedebug_data *state = (struct filedebug_data *)vstate;
	tape_filemarks_t count_fm = 0;
	tape_block_t     i;

	ltfsmsg(LTFS_DEBUG, "12152D", "locate", (unsigned long long)dest.partition,
		(unsigned long long)dest.block);

	if (!state->ready) {
		ltfsmsg(LTFS_ERR, "12191E");
		rc = -EDEV_NOT_READY;
		return rc;
	}
	if (dest.partition >= MAX_PARTITIONS || dest.partition < 0) {
		ltfsmsg(LTFS_ERR, "12192E", (unsigned long)dest.partition);
		rc = -EDEV_INVALID_ARG;
		return rc;
	}

	state->current_position.partition = dest.partition;
	if (state->eod[dest.partition] == MISSING_EOD &&
		state->last_block[dest.partition] < dest.block)
			state->current_position.block = state->last_block[dest.partition] + 1;
	else if (state->eod[dest.partition] < dest.block)
		state->current_position.block = state->eod[dest.partition];
	else
		state->current_position.block = dest.block;
	pos->partition = state->current_position.partition;
	pos->block     = state->current_position.block;

	for(i = 0; i < state->current_position.block; ++i) {
		char *fname;

		fname = _filedebug_make_filename(state, state->current_position.partition,
										 i, rec_suffixes[SUFFIX_FILEMARK]);
		if (!fname) {
			ltfsmsg(LTFS_ERR, "12193E");
			rc = -EDEV_NO_MEMORY;
			return rc;
		}

		rc = _filedebug_check_file(fname);
		if (rc == 1)
			++count_fm;
		free(fname);
	}

	rc = 0;
	state->current_position.filemarks = count_fm;
	pos->filemarks = state->current_position.filemarks;

	if (state->p0_warning && state->current_position.partition == 0 &&
		state->current_position.block >= state->p0_warning)
		pos->early_warning = true;
	else if (state->p1_warning && state->current_position.partition == 1 &&
		state->current_position.block >= state->p1_warning)
		pos->early_warning = true;
	if (state->p0_p_warning && state->current_position.partition == 0 &&
		state->current_position.block >= state->p0_p_warning)
		pos->programmable_early_warning = true;
	else if (state->p1_p_warning && state->current_position.partition == 1 &&
		state->current_position.block >= state->p1_p_warning)
		pos->programmable_early_warning = true;
	return rc;
}

int filedebug_space(void *vstate, size_t count, TC_SPACE_TYPE type, struct tc_position *pos)
{
	int rc = 0;
	struct filedebug_data *state = (struct filedebug_data *)vstate;
	int ret_fm;
	tape_filemarks_t count_fm = 0;
	tape_block_t     i;

	if (!state->ready) {
		ltfsmsg(LTFS_ERR, "12194E");
		rc = -EDEV_NOT_READY;
		return rc;
	}

	switch(type) {
		case TC_SPACE_EOD:
			ltfsmsg(LTFS_DEBUG, "12153D", "space to EOD");
			state->current_position.block = state->eod[state->current_position.partition];
			if(state->current_position.block == MISSING_EOD) {
				rc = -EDEV_RW_PERM;
				return rc;
			} else
				rc = 0;
			break;
		case TC_SPACE_FM_F:
			ltfsmsg(LTFS_DEBUG, "12154D", "space forward file marks", (unsigned long long)count);
			if(state->current_position.block == MISSING_EOD) {
				rc = -EDEV_RW_PERM;
				return rc;
			} else
				rc = _filedebug_space_fm(state, count, false);
			break;
		case TC_SPACE_FM_B:
			ltfsmsg(LTFS_DEBUG, "12154D", "space back file marks", (unsigned long long)count);
			if(state->current_position.block == MISSING_EOD) {
				rc = -EDEV_RW_PERM;
				return rc;
			} else
				rc = _filedebug_space_fm(state, count, true);
			break;
		case TC_SPACE_F:
			ltfsmsg(LTFS_DEBUG, "12154D", "space forward records", (unsigned long long)count);
			if(state->current_position.block == MISSING_EOD) {
				rc = -EDEV_RW_PERM;
				return rc;
			} else
				rc = _filedebug_space_rec(state, count, false);
			break;
		case TC_SPACE_B:
			ltfsmsg(LTFS_DEBUG, "12154D", "space back records", (unsigned long long)count);
			if(state->current_position.block == MISSING_EOD) {
				rc = -EDEV_RW_PERM;
				return rc;
			} else
				rc = _filedebug_space_rec(state, count, true);
			break;
		default:
			ltfsmsg(LTFS_ERR, "12127E");
			rc = -EDEV_INVALID_ARG;
			return rc;
	}

	pos->block = state->current_position.block;

	for(i = 0; i < state->current_position.block; ++i) {
		char *fname;

		fname = _filedebug_make_filename(state, state->current_position.partition,
										 i, rec_suffixes[SUFFIX_FILEMARK]);
		if (!fname) {
			ltfsmsg(LTFS_ERR, "12195E");
			rc = -EDEV_NO_MEMORY;
			return rc;
		}

		ret_fm = _filedebug_check_file(fname);
		if (ret_fm == 1)
			++count_fm;
		free(fname);
	}

	state->current_position.filemarks = count_fm;
	pos->filemarks = state->current_position.filemarks;

	if (state->p0_warning && state->current_position.partition == 0 &&
		state->current_position.block >= state->p0_warning)
		pos->early_warning = true;
	else if (state->p1_warning && state->current_position.partition == 1 &&
		state->current_position.block >= state->p1_warning)
		pos->early_warning = true;
	if (state->p0_p_warning && state->current_position.partition == 0 &&
		state->current_position.block >= state->p0_p_warning)
		pos->programmable_early_warning = true;
	else if (state->p1_p_warning && state->current_position.partition == 1 &&
		state->current_position.block >= state->p1_p_warning)
		pos->programmable_early_warning = true;
	return rc;
}

/**
 * NOTE: real tape drives erase from the current position. This function erases the entire
 * partition. The erase function is unused externally, but this implementation will need to be
 * fixed if it is ever needed.
 */
int filedebug_erase(void *vstate, struct tc_position *pos, [[maybe_unused]] bool long_erase)
{
	int ret;
	struct filedebug_data *state = (struct filedebug_data *)vstate;

	if (!state->ready) {
		ltfsmsg(LTFS_ERR, "12196E");
		return -EDEV_NOT_READY;
	}

	ltfsmsg(LTFS_DEBUG, "12197D", (unsigned long)state->current_position.partition);
	pos->block     = state->current_position.block;
	pos->filemarks = state->current_position.filemarks;

	ret = _filedebug_write_eod(state);
	return ret;
}

int filedebug_load(void *vstate, struct tc_position *pos)
{
	struct filedebug_data *state = (struct filedebug_data *)vstate;
	int ret;
	unsigned int i;
	uint64_t wp;
	FILE *infile;
	char buf[1024], *dirlink;
	DWORD attr;

	if (state->ready)
		return DEVICE_GOOD; /* already loaded the tape */

	if (state->filename) {
		ltfsmsg(LTFS_INFO, "12261I", state->filename);
		fopen_s(&infile, state->filename, "rb");
		if (!infile) {
			ltfsmsg(LTFS_ERR, "12263E", state->filename);
			return -EDEV_INTERNAL_ERROR;
		}
		memset(buf, 0, sizeof(buf));
		dirlink = fgets(buf, sizeof(buf), infile);
		fclose(infile);
		if (!dirlink) {
			ltfsmsg(LTFS_ERR, "12264E", state->filename);
			return -EDEV_INTERNAL_ERROR;
		}

		dirlink[strcspn(dirlink, "\r\n")] = '\0';

		if(!strcmp(dirlink, "empty")) {
			ltfsmsg(LTFS_INFO, "12265I", state->filename);
			return -EDEV_NO_MEDIUM;
		}

		if(state->dirname) {
			free(state->dirname);
			state->dirname = nullptr;
		}

		ret = ltfs_asprintf(&state->dirname, "%s/%s", state->dirbase, dirlink);
		if (ret < 0) {
			ltfsmsg(LTFS_ERR, "10001E", "Directory name pointed by redirectiong file");
			return -EDEV_INTERNAL_ERROR;
		}

		/* make sure directory exists */
		attr = _fd_attributes(state->dirname);
		if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
			ltfsmsg(LTFS_ERR, "12266E", state->dirname);
			return -EDEV_NO_MEDIUM;
		}
	}

	ltfsmsg(LTFS_INFO, "12262I", state->dirname);

	state->ready = true;

	for (i=0; i<MAX_PARTITIONS; ++i) {
		ret = filedebug_search_eod(state, i);
		if (ret < 0) {
			ltfsmsg(LTFS_ERR, "12198E", i, ret);
			return -EDEV_INTERNAL_ERROR;
		}
	}

	state->current_position.partition = 0;
	state->current_position.block     = 0;
	state->current_position.filemarks = 0;
	state->partitions = MAX_PARTITIONS;

	pos->partition = state->current_position.partition;
	pos->block     = state->current_position.block;
	pos->filemarks = state->current_position.filemarks;

	wp = 0;
	if(_get_wp(vstate, &wp) != 0) {
		ltfsmsg(LTFS_ERR, "12199E");
		return -EDEV_INTERNAL_ERROR;
	}

	state->write_pass_prev = wp;
	state->write_pass = wp;

	return DEVICE_GOOD;
}

int filedebug_unload(void *vstate, struct tc_position *pos)
{
	struct filedebug_data *state = (struct filedebug_data *)vstate;

	state->ready = false;
	state->current_position.partition = 0;
	state->current_position.block     = 0;
	state->current_position.filemarks = 0;

	pos->partition = state->current_position.partition;
	pos->block     = state->current_position.block;
	pos->filemarks = state->current_position.filemarks;

	return DEVICE_GOOD;
}

int filedebug_readpos(void *vstate, struct tc_position *pos)
{
	struct filedebug_data *state = (struct filedebug_data *)vstate;

	if (!state->ready) {
		ltfsmsg(LTFS_ERR, "12200E");
		return -EDEV_NOT_READY;
	}

	pos->partition = state->current_position.partition;
	pos->block     = state->current_position.block;
	pos->filemarks = state->current_position.filemarks;

	ltfsmsg(LTFS_DEBUG, "12155D", "readpos", (unsigned long long)state->current_position.partition,
		(unsigned long long)state->current_position.block,
		(unsigned long long)state->current_position.filemarks);
	return DEVICE_GOOD;
}

int filedebug_setcap(void *vstate, [[maybe_unused]] uint16_t proportion)
{
	struct filedebug_data *state = (struct filedebug_data *)vstate;
	struct tc_position pos;

	if(state->current_position.partition != 0 ||
		state->current_position.block != 0)
	{
		ltfsmsg(LTFS_ERR, "12226E");
		return -EDEV_ILLEGAL_REQUEST;
	}

	state->partitions = 1;

	/* erase all partitions */
	state->current_position.partition = 1;
	state->current_position.block = 0;
	filedebug_erase(state, &pos, false);
	state->current_position.partition = 0;
	state->current_position.block = 0;
	filedebug_erase(state, &pos, false);

	return DEVICE_GOOD;
}

int filedebug_format(void *vstate, TC_FORMAT_TYPE format, [[maybe_unused]] const char *vol_name, [[maybe_unused]] const char *barcode_name, [[maybe_unused]] const char *vol_mam_uuid)
{
	struct filedebug_data *state = (struct filedebug_data *)vstate;
	struct tc_position pos;

	if(state->current_position.partition != 0 ||
		state->current_position.block != 0)
	{
		ltfsmsg(LTFS_ERR, "12201E");
		return -EDEV_ILLEGAL_REQUEST;
	}

	switch(format){
		case TC_FORMAT_DEFAULT:
			state->partitions = 1;
			break;
		case TC_FORMAT_PARTITION:
		case TC_FORMAT_DEST_PART:
			state->partitions = 2;
			break;
		default:
			ltfsmsg(LTFS_ERR, "12202E");
			return -EDEV_INVALID_ARG;
	}

	/* erase all partitions */
	state->current_position.partition = 1;
	state->current_position.block = 0;
	filedebug_erase(state, &pos, false);
	state->current_position.partition = 0;
	state->current_position.block = 0;
	filedebug_erase(state, &pos, false);

	return DEVICE_GOOD;
}

int filedebug_remaining_capacity(void *vstate, struct tc_remaining_cap *cap)
{
	struct filedebug_data *state = (struct filedebug_data *)vstate;

	if (!state->ready) {
		ltfsmsg(LTFS_ERR, "12203E");
		return DEVICE_GOOD;
	}

	cap->remaining_p0 = 6UL * (GB / MB);
	cap->max_p0       = 6UL * (GB / MB);

	if(state->partitions == 2) {
		cap->remaining_p1 = 6UL * (GB / MB);
		cap->max_p1       = 6UL * (GB / MB);
	} else {
		cap->remaining_p1 = 0;
		cap->max_p1       = 0;
	}

	return DEVICE_GOOD;
}

int filedebug_get_cartridge_health([[maybe_unused]] void *device, struct tc_cartridge_health *cart_health)
{
	cart_health->mounts           = UNSUPPORTED_CARTRIDGE_HEALTH;
	cart_health->written_ds       = UNSUPPORTED_CARTRIDGE_HEALTH;
	cart_health->write_temps      = UNSUPPORTED_CARTRIDGE_HEALTH;
	cart_health->write_perms      = UNSUPPORTED_CARTRIDGE_HEALTH;
	cart_health->read_ds          = UNSUPPORTED_CARTRIDGE_HEALTH;
	cart_health->read_temps       = UNSUPPORTED_CARTRIDGE_HEALTH;
	cart_health->read_perms       = UNSUPPORTED_CARTRIDGE_HEALTH;
	cart_health->write_perms_prev = UNSUPPORTED_CARTRIDGE_HEALTH;
	cart_health->read_perms_prev  = UNSUPPORTED_CARTRIDGE_HEALTH;
	cart_health->written_mbytes   = UNSUPPORTED_CARTRIDGE_HEALTH;
	cart_health->read_mbytes      = UNSUPPORTED_CARTRIDGE_HEALTH;
	cart_health->passes_begin     = UNSUPPORTED_CARTRIDGE_HEALTH;
	cart_health->passes_middle    = UNSUPPORTED_CARTRIDGE_HEALTH;
	cart_health->tape_efficiency  = UNSUPPORTED_CARTRIDGE_HEALTH;

	return DEVICE_GOOD;
}

int filedebug_get_tape_alert([[maybe_unused]] void *device, uint64_t *tape_alert)
{
	*tape_alert = 0;
	return DEVICE_GOOD;
}

int filedebug_clear_tape_alert([[maybe_unused]] void *device, [[maybe_unused]] uint64_t tape_alert)
{
	return DEVICE_GOOD;
}





int filedebug_logsense([[maybe_unused]] void *device, [[maybe_unused]] const uint8_t page, [[maybe_unused]] unsigned char *buf, [[maybe_unused]] const size_t size)
{
	ltfsmsg(LTFS_ERR, "10007E", __FUNCTION__);
	return -EDEV_UNSUPPORTED_FUNCTION;
}

int filedebug_modesense([[maybe_unused]] void *device, [[maybe_unused]] const uint8_t page, [[maybe_unused]] const TC_MP_PC_TYPE pc, [[maybe_unused]] const uint8_t subpage, unsigned char *buf, const size_t size)
{
	/* Only clear buffer */
	memset(buf, 0, size);
	return DEVICE_GOOD;
}

int filedebug_modeselect([[maybe_unused]] void *device, [[maybe_unused]] unsigned char *buf, [[maybe_unused]] const size_t size)
{
	/* Do nothing */
	return DEVICE_GOOD;
}

int filedebug_reserve_unit(void *vstate)
{
	struct filedebug_data *state = (struct filedebug_data *)vstate;
	if (state->device_reserved) {
		ltfsmsg(LTFS_ERR, "12204E");
		return -EDEV_ILLEGAL_REQUEST;
	}
	state->device_reserved = true;
	return DEVICE_GOOD;
}

int filedebug_release_unit(void *vstate)
{
	struct filedebug_data *state = (struct filedebug_data *)vstate;
	state->device_reserved = false;
	return DEVICE_GOOD;
}

int filedebug_prevent_medium_removal(void *vstate)
{
	struct filedebug_data *state = (struct filedebug_data *)vstate;
	if (!state->ready) {
		ltfsmsg(LTFS_ERR, "12205E");
		return -EDEV_NOT_READY;
	}
	state->medium_locked = true; /* TODO: fail if medium is already locked? */
	return DEVICE_GOOD;
}

int filedebug_allow_medium_removal(void *vstate)
{
	struct filedebug_data *state = (struct filedebug_data *)vstate;
	if (!state->ready) {
		ltfsmsg(LTFS_ERR, "12206E");
		return -EDEV_NOT_READY;
	}
	state->medium_locked = false;
	return DEVICE_GOOD;
}

/* Mirror READ ATTRIBUTE with on-disk MAM records, including vendor IDs. */
static int filedebug_read_mam(void *vstate, const tape_partition_t part, uint8_t action,
    uint16_t id, unsigned char *buf, size_t size, size_t *received)
{
    struct filedebug_data *state = (struct filedebug_data *)vstate;
    size_t length = 0;
    *received = 0;
    if (part > 1 || action > 1 || size < 4)
        return -LTFS_BAD_ARG;
    memset(buf, 0, size);
    if (action == 1) {
        char *pattern = nullptr;
        WIN32_FIND_DATAA fd;
        HANDLE find;
        uint64_t present[65536 / 64] = {0};   /* one bit per attribute ID */
        unsigned int p, a, i;
        char extra;
        ltfs_asprintf(&pattern, "%s/*", state->dirname);
        if (!pattern)
            return -LTFS_NO_MEMORY;
        find = FindFirstFileA(pattern, &fd);
        free(pattern);
        if (find == INVALID_HANDLE_VALUE && GetLastError() != ERROR_FILE_NOT_FOUND)
            return -EDEV_CM_PERM;
        if (find != INVALID_HANDLE_VALUE) {
            do {
                if (sscanf_s(fd.cFileName, "attr_%u_%x%c", &p, &a, &extra, 1) != 2 ||
                    p != part || a > 65535)
                    continue;
                /* A zero-length write deletes the attribute, as on a real drive. */
                if (fd.nFileSizeHigh || fd.nFileSizeLow > 5)
                    present[a / 64] |= 1ull << (a % 64);
            } while (FindNextFileA(find, &fd));
            FindClose(find);
        }
        /* Like the drive: truncate at the allocation length, report full length. */
        for (i = 0; i <= 65535; ++i) {
            if (!(present[i / 64] >> (i % 64) & 1))
                continue;
            if (4 + length < size)
                buf[4 + length] = (unsigned char)(i >> 8);
            if (5 + length < size)
                buf[5 + length] = (unsigned char)i;
            length += 2;
        }
    } else {
        char *fname = _filedebug_make_attrname(state, part, id);
        WIN32_FILE_ATTRIBUTE_DATA info;
        wchar_t *wname;
        ptrdiff_t n;
        uint64_t file_size;
        if (!fname)
            return -LTFS_NO_MEMORY;
        wname = utf8_to_wide(fname);
        if (!wname || !GetFileAttributesExW(wname, GetFileExInfoStandard, &info)) {
            DWORD err = GetLastError();
            free(wname);
            free(fname);
            return err == ERROR_FILE_NOT_FOUND ? -LTFS_NO_XATTR : -EDEV_CM_PERM;
        }
        free(wname);
        file_size = ((uint64_t)info.nFileSizeHigh << 32) | info.nFileSizeLow;
        if (file_size < 5 || file_size > 5 + 65535) {
            free(fname);
            return -LTFS_UNEXPECTED_VALUE;
        }
        if (file_size == 5) { /* deleted by a zero-length write */
            free(fname);
            return -LTFS_NO_XATTR;
        }
        /* Like the drive: truncate at the allocation length, report full length. */
        length = (size_t)file_size < size - 4 ? (size_t)file_size : size - 4;
        n = _fd_read_file(fname, buf + 4, length);
        free(fname);
        if (n < 0 || (size_t)n != length)
            return -EDEV_CM_PERM;
        if (length >= 5 && file_size != 5u + ltfs_betou16(buf + 7))
            return -LTFS_UNEXPECTED_VALUE;
        ltfs_u32tobe(buf, (uint32_t)file_size);
        *received = length + 4;
        return 0;
    }
    ltfs_u32tobe(buf, (uint32_t)length);
    *received = length + 4 < size ? length + 4 : size;
    return 0;
}

int filedebug_read_attribute(void *vstate, const tape_partition_t part, const uint16_t id
							 , unsigned char *buf, const size_t size)
{
	struct filedebug_data *state = (struct filedebug_data *)vstate;
	char *fname;
	ptrdiff_t bytes_read;

	ltfsmsg(LTFS_DEBUG, "12152D", "readattr", (unsigned long long)part, (unsigned long long)id);

	/* Open attribute record */
	fname = _filedebug_make_attrname(state, part, id);
	if (!fname)
		return -EDEV_NO_MEMORY;
	bytes_read = _fd_read_file(fname, buf, size);
	free(fname);
	if (bytes_read < 0) {
		ltfsmsg(LTFS_WARN, "12207W", (int)GetLastError());
		return -EDEV_CM_PERM;
	}

	return DEVICE_GOOD;
}

int filedebug_write_attribute(void *vstate, const tape_partition_t part
							  , const unsigned char *buf, const size_t size)
{
	struct filedebug_data *state = (struct filedebug_data *)vstate;
	char *fname;
	uint16_t id, attr_size;
	size_t i = 0;

	while(size > i)
	{
		id = ltfs_betou16(buf + i);
		attr_size = ltfs_betou16(buf + (i + 3));

		ltfsmsg(LTFS_DEBUG, "12209D", id, attr_size);

		/* Create attribute record */
		fname = _filedebug_make_attrname(state, part, id);
		if (!fname) {
			ltfsmsg(LTFS_ERR, "12210E");
			return -EDEV_NO_MEMORY;
		}
		/* Each attribute gets its own file holding just its header and value */
		if (_fd_write_file(fname, buf + i, (size_t)attr_size + 5) < 0) {
			ltfsmsg(LTFS_ERR, "12158E", (int)GetLastError());
			free(fname);
			return -EDEV_CM_PERM;
		}
		free(fname);

		i += (attr_size + 5); /* Add header size of an attribute */
	}

	return DEVICE_GOOD;
}

int filedebug_allow_overwrite([[maybe_unused]] void *device, [[maybe_unused]] const struct tc_position pos)
{
	return DEVICE_GOOD;
}

int filedebug_report_density([[maybe_unused]] void *device, struct tc_density_report *rep, [[maybe_unused]] bool medium)
{
	/* Always return LTO5 */
	rep->size = 1;
	rep->density[0].primary   = TC_DC_LTO5;
	rep->density[0].secondary = TC_DC_LTO5;
	return DEVICE_GOOD;
}

int filedebug_get_eod_status(void *vstate, int partition)
{
	struct filedebug_data *state = (struct filedebug_data *)vstate;

	if(state->eod[partition] == MISSING_EOD)
		return EOD_MISSING;
	else
		return EOD_GOOD;
}

int filedebug_set_compression(void *vstate, [[maybe_unused]] bool enable_compression, struct tc_position *pos)
{
	struct filedebug_data *state = (struct filedebug_data *)vstate;
	if (!state->ready) {
		ltfsmsg(LTFS_ERR, "12211E");
		return -EDEV_NOT_READY;
	}
	pos->block = state->current_position.block;
	pos->filemarks = state->current_position.filemarks;
	return DEVICE_GOOD;
}

int filedebug_set_default([[maybe_unused]] void *device)
{
	return DEVICE_GOOD;
}

int filedebug_get_parameters(void *vstate, struct tc_drive_param *drive_param)
{
	struct filedebug_data *state = (struct filedebug_data *)vstate;

	drive_param->max_blksize = FILE_DEBUG_MAX_BLOCK_SIZE;
	drive_param->logical_write_protect = false;
	drive_param->write_protect = state->emulate_readonly;

	return DEVICE_GOOD;
}

const char *filedebug_default_device_name(void)
{
	return filedebug_default_device;
}

/**
 * examine given directory to find EOD for a partition.
 * returns 0 on success, negative value on error
 * on success, sets the tape position to EOD on the given partition.
 */
int filedebug_search_eod(struct filedebug_data *state, int partition)
{
	char *fname;
	size_t fname_len;
	int ret;
	int i;
	int f[3] = { 1, 1, 0 };

	state->current_position.partition = partition;
	state->current_position.block     = 0;

	/* loop until an EOD mark is found or no record is found */
	while ((f[0] || f[1]) && !f[2]) {
		/* check for a record */
		fname = _filedebug_make_current_filename(state, '.');
		if (!fname) {
			ltfsmsg(LTFS_ERR, "12213E");
			return -EDEV_NO_MEMORY;
		}
		fname_len = strlen(fname);

		for (i=0; i<3; ++i) {
			fname[fname_len-1] = rec_suffixes[i];
			f[i] = _filedebug_check_file(fname);
			if (f[i] < 0) {
				ltfsmsg(LTFS_ERR, "12214E", f[i]);
				free(fname);
				return f[i];
			}
		}

		free(fname);
		++state->current_position.block;
	}
	--state->current_position.block;

	if(!f[2] && state->current_position.block != 0) {
		state->last_block[state->current_position.partition] = state->current_position.block;
		state->eod[state->current_position.partition] = MISSING_EOD;
	} else {
		ret = _filedebug_write_eod(state);
		if (ret < 0) {
			ltfsmsg(LTFS_ERR, "12215E", ret);
			return ret;
		}
	}

	return DEVICE_GOOD;
}

/**
 * Write an EOD mark at the current tape position, remove extra records, and
 * update the EOD in the state variable.
 * Returns 0 on success, negative value on failure.
 */
int _filedebug_write_eod(struct filedebug_data *state)
{
	char *fname;
	int ret;
	uint64_t i;
	bool remove_extra_rec = true;

	if(state->eod[state->current_position.partition] == MISSING_EOD)
		remove_extra_rec = false;

	/* remove any existing record at this position */
	ret = _filedebug_remove_current_record(state);
	if (ret < 0) {
		ltfsmsg(LTFS_ERR, "12216E", ret);
		return ret;
	}

	/* create EOD record */
	fname = _filedebug_make_current_filename(state, 'E');
	if (!fname) {
		ltfsmsg(LTFS_ERR, "12217E");
		return -EDEV_NO_MEMORY;
	}
	ret = _fd_write_file(fname, nullptr, 0);
	free(fname);
	if (ret < 0) {
		ltfsmsg(LTFS_ERR, "12218E", (int)GetLastError());
		return -EDEV_RW_PERM;
	}

	if(remove_extra_rec) {
		/* remove records following this position */
		for (i=state->current_position.block+1; i<=state->eod[state->current_position.partition]; ++i) {
			ret = _filedebug_remove_record(state, state->current_position.partition, i);
			if (ret < 0) {
				ltfsmsg(LTFS_ERR, "12219E", ret);
				return ret;
			}
		}
	}

	state->last_block[state->current_position.partition] = state->current_position.block - 1;
	state->eod[state->current_position.partition] = state->current_position.block;
	return DEVICE_GOOD;
}

/**
 * Delete the file associated with the current tape position.
 */
int _filedebug_remove_current_record(const struct filedebug_data *state)
{
	return _filedebug_remove_record(state
									, state->current_position.partition
									, state->current_position.block);
}

/**
 * Delete the file associated with a given tape position.
 * @return 1 on successful delete, 0 if no file found, negative on error.
 */
int _filedebug_remove_record(const struct filedebug_data *state,
	int partition, uint64_t blknum)
{
	char *fname;
	size_t fname_len;
	int i;

	fname = _filedebug_make_filename(state, partition, blknum, '.');
	if (!fname) {
		ltfsmsg(LTFS_ERR, "12220E");
		return -EDEV_NO_MEMORY;
	}
	fname_len = strlen(fname);

	for (i=0; i<3; ++i) {
		fname[fname_len-1] = rec_suffixes[i];
		if (_fd_delete(fname) < 0) {
			ltfsmsg(LTFS_ERR, "12221E", (int)GetLastError());
			free(fname);
			return -EDEV_RW_PERM;
		}
	}
	fname[fname_len-1] = SUFFIX_KEY;
	_fd_delete(fname);

	free(fname);
	return DEVICE_GOOD;
}

/**
 * Check for the existence and writability of a file.
 * This function is silent: callers are expected to report errors for themselves.
 * @return 1 on success, 0 if file does not exist, and -errno on error
 */
int _filedebug_check_file(const char *fname)
{
	HANDLE h = _fd_open(fname, GENERIC_READ | GENERIC_WRITE, OPEN_EXISTING);

	if (h == INVALID_HANDLE_VALUE)
		return GetLastError() == ERROR_FILE_NOT_FOUND ? 0 : -EDEV_RW_PERM;
	CloseHandle(h);
	return 1;
}

/**
 * Call _filedebug_make_filename with the current tape position
 */
char *_filedebug_make_current_filename(const struct filedebug_data *state, char type)
{
	return _filedebug_make_filename(state
									, state->current_position.partition
									, state->current_position.block
									, type);
}

/**
 * Make filename for a record.
 * Returns a string on success or NULL on failure. The caller is responsible for freeing
 * the returned memory. Failure probably means asprintf couldn't allocate memory.
 */
char *_filedebug_make_filename(const struct filedebug_data *state,
	int part, uint64_t pos, char type)
{
	char *fname;
	int ret;
	ret = ltfs_asprintf(&fname, "%s/%d_%"PRIu64"_%c", state->dirname, part, pos, type);
	if (ret < 0) {
		ltfsmsg(LTFS_ERR, "10001E", __FUNCTION__);
		return nullptr;
	}
	return fname;
}

/**
 * Make filename for a Attribute.
 * Returns a string on success or NULL on failure. The caller is responsible for freeing
 * the returned memory. Failure probably means asprintf couldn't allocate memory.
 */
char *_filedebug_make_attrname(const struct filedebug_data *state, int part, int id)
{
	char *fname;
	int ret;
	ret = ltfs_asprintf(&fname, "%s/attr_%d_%x", state->dirname, part, id);
	if (ret < 0) {
		ltfsmsg(LTFS_ERR, "10001E", __FUNCTION__);
		return nullptr;
	}
	return fname;
}

/**
 * Space over filemarks. Position immediately after the FM if spacing forwards, or
 * immediately before it if spacing backwards.
 * @param state the tape state
 * @param count number of filemarks to skip
 * @param back true to skip backwards, false to skip forwards
 * @return 0 on success or a negative value on error
 */
int _filedebug_space_fm(struct filedebug_data *state, uint64_t count, bool back)
{
	char *fname;
	uint64_t fm_count = 0;
	int ret;

	if (count == 0)
		return DEVICE_GOOD;

	if (back && state->current_position.block > 0)
		--state->current_position.block;

	while (1) {
		if (!back &&
			state->current_position.block == state->eod[state->current_position.partition]) {
			ltfsmsg(LTFS_ERR, "12222E");
			return -EDEV_EOD_DETECTED;
		}

		if (!back &&
			state->current_position.block == state->last_block[state->current_position.partition] + 1) {
			return -EDEV_RW_PERM;
		}

		fname = _filedebug_make_current_filename(state, rec_suffixes[SUFFIX_FILEMARK]);
		if (!fname) {
			ltfsmsg(LTFS_ERR, "12223E");
			return -EDEV_NO_MEMORY;
		}
		ret = _filedebug_check_file(fname);
		free(fname);
		if (ret < 0) {
			ltfsmsg(LTFS_ERR, "12224E", ret);
			return ret;
		} else if (ret > 0) {
			++fm_count;
			if (fm_count == count) {
				if (!back)
					++state->current_position.block;
				return DEVICE_GOOD;
			}
		}

		if (back) {
			if (state->current_position.block == 0) {
				ltfsmsg(LTFS_ERR, "12225E");
				return -EDEV_BOP_DETECTED;
			}
			--state->current_position.block;
		} else {
			++state->current_position.block;
		}
	}
}

/**
 * Space over records. If FM is encountered, position immediately after it if spacing forwards
 * or immediately before it if spacing backwards.
 * TODO returns -EIO if it encounters a FM or BOT/EOD. fix for correct behavior if needed.
 * TODO: add proper error reporting if this function is ever needed
 * NOTE: this function is not used for anything. It may or may not behave as advertised.
 * @param state the tape state
 * @param count number of records to skip
 * @param back true to skip backwards, false to skip forwards
 * @return 0 on success or a negative value on error
 */
int _filedebug_space_rec(struct filedebug_data *state, uint64_t count, bool back)
{
	char *fname;
	uint64_t rec_count = 0;
	int ret;

	if (count == 0)
		return DEVICE_GOOD;

	while (1) {
		if (!back &&
			state->current_position.block == state->eod[state->current_position.partition]) {
			return -EDEV_EOD_DETECTED;
		}

		if (!back &&
			state->current_position.block == state->last_block[state->current_position.partition] + 1) {
			return -EDEV_RW_PERM;
		}

		/* check for filemark */
		fname = _filedebug_make_current_filename(state, rec_suffixes[SUFFIX_FILEMARK]);
		if (!fname)
			return -EDEV_NO_MEMORY;
		ret = _filedebug_check_file(fname);
		free(fname);
		if (ret < 0)
			return ret;
		if (ret > 0 && (!back || rec_count > 0)) {
			if (!back)
				++state->current_position.block;
			return -EDEV_RW_PERM;
		}

		if (back) {
			if (state->current_position.block == 0) {
				return -EDEV_BOP_DETECTED;
			}
			--state->current_position.block;
		} else {
			++state->current_position.block;
		}

		++rec_count;
		if (rec_count == count) {
			return DEVICE_GOOD;
		}
	}
}

int _get_wp(struct filedebug_data *vstate, uint64_t *wp)
{
	int ret;
	unsigned char wp_data[TC_MAM_PAGE_VCR_SIZE + TC_MAM_PAGE_HEADER_SIZE];

	memset(wp_data, 0, sizeof(wp_data));

	*wp = 0;
	ret = filedebug_read_attribute(vstate, 0, TC_MAM_PAGE_VCR
								   , wp_data, sizeof(wp_data));
	if(ret == 0)
		*wp = ltfs_betou32(wp_data + 5);
	else
		ret = _set_wp(vstate, (uint64_t)1);

	return ret;
}

int _set_wp(struct filedebug_data *vstate, uint64_t wp)
{
	int ret;
	unsigned char wp_data[TC_MAM_PAGE_VCR_SIZE + TC_MAM_PAGE_HEADER_SIZE];

	ltfs_u16tobe(wp_data, TC_MAM_PAGE_VCR);
	wp_data[2] = 0;
	ltfs_u16tobe(wp_data + 3, TC_MAM_PAGE_VCR_SIZE);
	ltfs_u32tobe(wp_data + 5, (uint32_t)wp);

	ret = filedebug_write_attribute(vstate, 0, wp_data, sizeof(wp_data));

	return ret;
}

/**
 * Get valid device list. Returns an empty list because there's no way to enumerate
 * all the possible valid devices for this backend.
 */
#define DRIVE_FILE_PREFIX "Drive-"

int filedebug_get_device_list(struct tc_drive_info *buf, int count)
{
	char *filename, *devdir, line[1024];
	FILE *infile;
	WIN32_FIND_DATAA fd;
	HANDLE find;
	int deventries = 0;

	/* Create a file to indicate current directory of drive link (for tape file backend) */
	ltfs_asprintf(&filename, "%s/ltfs%lu", DRIVE_LIST_DIR, GetCurrentProcessId());
	if (!filename) {
		ltfsmsg(LTFS_ERR, "10001E", "filechanger_data drive file name");
		return -LTFS_NO_MEMORY;
	}
	ltfsmsg(LTFS_INFO, "12267I", filename);
	fopen_s(&infile, filename, "r");
	if (!infile) {
		ltfsmsg(LTFS_INFO, "12268I", filename);
		free(filename);
		return 0;
	} else {
		devdir = fgets(line, sizeof(line), infile);
		fclose(infile);
		free(filename);
		if (!devdir)
			return 0;
		devdir[strcspn(devdir, "\r\n")] = '\0';
	}

	ltfsmsg(LTFS_INFO, "12269I", devdir);
	ltfs_asprintf(&filename, "%s/*", devdir);
	if (!filename) {
		ltfsmsg(LTFS_ERR, "10001E", "filechanger_data drive file name");
		return -LTFS_NO_MEMORY;
	}
	find = FindFirstFileA(filename, &fd);
	free(filename);
	if (find == INVALID_HANDLE_VALUE) {
		if (GetLastError() != ERROR_FILE_NOT_FOUND)
			ltfsmsg(LTFS_ERR, "12270E", devdir);
		return 0;
	}

	do {
		if (strncmp(fd.cFileName, DRIVE_FILE_PREFIX, strlen(DRIVE_FILE_PREFIX)))
			continue;

		if (buf && deventries < count) {
			snprintf(buf[deventries].name, TAPE_DEVNAME_LEN_MAX, "%s/%s", devdir, fd.cFileName);
			snprintf(buf[deventries].vendor, TAPE_VENDOR_NAME_LEN_MAX, "DUMMY");
			snprintf(buf[deventries].model, TAPE_MODEL_NAME_LEN_MAX, "DUMMYDEV");
			snprintf(buf[deventries].serial_number, TAPE_SERIAL_LEN_MAX, "%s", &(fd.cFileName[strlen(DRIVE_FILE_PREFIX)]));
			ltfsmsg(LTFS_DEBUG, "12271D", buf[deventries].name, buf[deventries].vendor,
					buf[deventries].model, buf[deventries].serial_number);
		}

		deventries++;
	} while (FindNextFileA(find, &fd));

	FindClose(find);

	return deventries;
}

int filedebug_set_key(void *device, const unsigned char *keyalias, const unsigned char *key)
{
	struct filedebug_data *state = (struct filedebug_data *)device;

	if (keyalias && !key)
		return -EDEV_INVALID_ARG;
	state->key_set = keyalias != nullptr;
	if (keyalias) {
		memcpy(state->dki, keyalias, DKI_LENGTH);
		memcpy(state->dk, key, DK_LENGTH);
	}
	return DEVICE_GOOD;
}

int filedebug_get_keyalias(void *device, unsigned char **keyalias)
{
	struct filedebug_data *state = (struct filedebug_data *)device;
	char *fname;
	ptrdiff_t n;

	*keyalias = nullptr;
	fname = _filedebug_make_current_filename(state, SUFFIX_KEY);
	if (!fname)
		return -EDEV_NO_MEMORY;
	n = _fd_read_file(fname, state->next_dki, DKI_LENGTH);
	free(fname);
	if (n == DKI_LENGTH) /* otherwise the next block is not encrypted */
		*keyalias = state->next_dki;
	return DEVICE_GOOD;
}

int filedebug_takedump_drive([[maybe_unused]] void *device)
{
	/* Do nothing */
	return DEVICE_GOOD;
}



int filedebug_get_worm_status([[maybe_unused]] void *device, bool *is_worm)
{
	*is_worm = false;
	return DEVICE_GOOD;
}

/* LTFS 2.4/3.4.2 added a combined load/unload op; delegate to the existing
 * load/unload paths (the file emulator ignores the "hold" flag). */
int filedebug_loadunload(void *device, struct tc_position *pos, bool load, [[maybe_unused]] bool hold)
{
	return load ? filedebug_load(device, pos) : filedebug_unload(device, pos);
}

struct tape_ops filedebug_handler = {
	.loadunload             = filedebug_loadunload,
	.open                   = filedebug_open,
	.reopen                 = filedebug_reopen,
	.close                  = filedebug_close,
	.close_raw              = filedebug_close_raw,
	.is_connected           = filedebug_is_connected,
	.inquiry                = filedebug_inquiry,
	.test_unit_ready        = filedebug_test_unit_ready,
	.read                   = filedebug_read,
	.write                  = filedebug_write,
	.writefm                = filedebug_writefm,
	.rewind                 = filedebug_rewind,
	.locate                 = filedebug_locate,
	.space                  = filedebug_space,
	.erase                  = filedebug_erase,
	.load                   = filedebug_load,
	.unload                 = filedebug_unload,
	.readpos                = filedebug_readpos,
	.setcap                 = filedebug_setcap,
	.format                 = filedebug_format,
	.remaining_capacity     = filedebug_remaining_capacity,
	.logsense               = filedebug_logsense,
	.modesense              = filedebug_modesense,
	.modeselect             = filedebug_modeselect,
	.reserve_unit           = filedebug_reserve_unit,
	.release_unit           = filedebug_release_unit,
	.prevent_medium_removal = filedebug_prevent_medium_removal,
	.allow_medium_removal   = filedebug_allow_medium_removal,
	.write_attribute        = filedebug_write_attribute,
	.read_attribute         = filedebug_read_attribute,
	.read_mam               = filedebug_read_mam,
	.allow_overwrite        = filedebug_allow_overwrite,
	.report_density         = filedebug_report_density,
	.set_compression        = filedebug_set_compression,
	.set_default            = filedebug_set_default,
	.get_cartridge_health   = filedebug_get_cartridge_health,
	.get_tape_alert         = filedebug_get_tape_alert,
	.clear_tape_alert       = filedebug_clear_tape_alert,
	.get_parameters         = filedebug_get_parameters,
	.get_eod_status         = filedebug_get_eod_status,
	.get_device_list        = filedebug_get_device_list,
	.help_message           = filedebug_help_message,
	.parse_opts             = filedebug_parse_opts,
	.default_device_name    = filedebug_default_device_name,
	.set_key                = filedebug_set_key,
	.get_keyalias           = filedebug_get_keyalias,
	.takedump_drive         = filedebug_takedump_drive,
	.get_worm_status        = filedebug_get_worm_status,
	.update_mam_attr        = filedebug_update_mam_attr,
};

int filedebug_update_mam_attr([[maybe_unused]] void *device, [[maybe_unused]] TC_FORMAT_TYPE format,
	[[maybe_unused]] const char *vol_name, [[maybe_unused]] unsigned int attribute_id, [[maybe_unused]] const char *barcode_name, [[maybe_unused]] mam_lockval lockbit)
{
	/* MAM (cartridge memory) attributes don't exist in the file emulator;
	 * succeed as a no-op so format/mount flows continue. */
	return DEVICE_GOOD;
}

void *filedebug_get_ops(void)
{
	return &filedebug_handler;
}
