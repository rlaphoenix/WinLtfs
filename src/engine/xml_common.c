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
** FILE NAME:       xml_common.c
**
** DESCRIPTION:     XML reading and writing on the XmlLite parser built into Windows.
**
** AUTHORS:         Brian Biskeborn
**                  IBM Almaden Research Center
**                  bbiskebo@us.ibm.com
**
*************************************************************************************
*/

#define COBJMACROS
#include "engine/xml.h"

#include <wchar.h>
#include <objbase.h>
#include <xmllite.h>

/*
 * Byte stream handed to XmlLite: a minimal ISequentialStream whose reads and writes go to
 * caller-supplied callbacks (tape blocks, a file or memory).
 */
struct xml_stream {
	ISequentialStream iface;
	LONG refs;
	xml_read_fn read;
	xml_write_fn write;
	void *ctx;
	bool failed;
};

static HRESULT STDMETHODCALLTYPE stream_query(ISequentialStream *This, REFIID riid, void **out)
{
	if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_ISequentialStream)) {
		*out = This;
		ISequentialStream_AddRef(This);
		return S_OK;
	}
	*out = nullptr;
	return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE stream_addref(ISequentialStream *This)
{
	return InterlockedIncrement(&((struct xml_stream *)This)->refs);
}

static ULONG STDMETHODCALLTYPE stream_release(ISequentialStream *This)
{
	LONG n = InterlockedDecrement(&((struct xml_stream *)This)->refs);

	if (n == 0)
		free(This);
	return n;
}

static HRESULT STDMETHODCALLTYPE stream_read(ISequentialStream *This, void *buf, ULONG size, ULONG *done)
{
	struct xml_stream *s = (struct xml_stream *)This;
	int n = s->read(s->ctx, buf, (int)min(size, INT_MAX));

	if (n < 0) {
		s->failed = true;
		return E_FAIL;
	}
	if (done)
		*done = (ULONG)n;
	return (ULONG)n < size ? S_FALSE : S_OK;
}

static HRESULT STDMETHODCALLTYPE stream_write(ISequentialStream *This, const void *buf, ULONG size, ULONG *done)
{
	struct xml_stream *s = (struct xml_stream *)This;

	if (s->write(s->ctx, buf, (int)size) < 0) {
		s->failed = true;
		return STG_E_CANTSAVE;
	}
	if (done)
		*done = size;
	return S_OK;
}

static ISequentialStreamVtbl stream_vtbl = {
	stream_query, stream_addref, stream_release, stream_read, stream_write
};

static struct xml_stream *stream_new(xml_read_fn read, xml_write_fn write, void *ctx)
{
	struct xml_stream *s = calloc(1, sizeof(*s));

	if (s) {
		s->iface.lpVtbl = &stream_vtbl;
		s->refs = 1;
		s->read = read;
		s->write = write;
		s->ctx = ctx;
	}
	return s;
}

/* Grow a buffer to hold at least size bytes. Returns false if out of memory. */
static bool grow(char **buf, size_t *cap, size_t size)
{
	char *p;

	if (size <= *cap)
		return true;
	size = max(size, *cap * 2);
	p = realloc(*buf, size);
	if (! p)
		return false;
	*buf = p;
	*cap = size;
	return true;
}

/* UTF-8 of the wide string w (len characters) into *buf; NULL on failure. */
static char *to_utf8(char **buf, size_t *cap, const wchar_t *w, UINT len)
{
	int n = len ? WideCharToMultiByte(CP_UTF8, 0, w, len, nullptr, 0, nullptr, nullptr) : 0;

	if ((len && n <= 0) || ! grow(buf, cap, (size_t)n + 1))
		return nullptr;
	if (len)
		WideCharToMultiByte(CP_UTF8, 0, w, len, *buf, n, nullptr, nullptr);
	(*buf)[n] = '\0';
	return *buf;
}

/* Wide copy of the UTF-8 string s into *buf; NULL on failure or invalid UTF-8. */
static wchar_t *to_wide(wchar_t **buf, size_t *cap, const char *s)
{
	int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, nullptr, 0);
	char *b = (char *)*buf;
	size_t bytes = *cap * sizeof(wchar_t);

	if (n <= 0 || ! grow(&b, &bytes, (size_t)n * sizeof(wchar_t)))
		return nullptr;
	*buf = (wchar_t *)b;
	*cap = bytes / sizeof(wchar_t);
	MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, *buf, n);
	return *buf;
}

/*
 * Reader
 */

struct xml_name {
	wchar_t *wide;
	UINT len;
	char *utf8;
};

struct xml_reader {
	IXmlReader *reader;
	XmlNodeType type;
	const char *name;          /* interned: stays valid until the reader is closed */
	char *value;
	size_t value_cap;
	char *attr;
	size_t attr_cap;
	char encoding[32];
	void *source;              /* input state the reader owns, freed with it */
	struct xml_name *names;    /* element names seen so far */
	size_t name_count;
};

struct xml_memory {
	const char *buf;
	size_t size, pos;
};

static int memory_read(void *ctx, char *buf, int len)
{
	struct xml_memory *m = ctx;
	size_t n = min((size_t)len, m->size - m->pos);

	memcpy(buf, m->buf + m->pos, n);
	m->pos += n;
	return (int)n;
}

struct xml_reader *xml_reader_open(xml_read_fn read, void *ctx)
{
	struct xml_reader *r = calloc(1, sizeof(*r));
	struct xml_stream *s = stream_new(read, nullptr, ctx);

	if (! r || ! s || FAILED(CreateXmlReader(&IID_IXmlReader, (void **)&r->reader, nullptr))) {
		ltfsmsg(LTFS_ERR, "17007E");
		free(s);
		free(r);
		return nullptr;
	}
	IXmlReader_SetProperty(r->reader, XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit);
	IXmlReader_SetInput(r->reader, (IUnknown *)&s->iface);
	ISequentialStream_Release(&s->iface);
	return r;
}

struct xml_reader *xml_reader_open_memory(const char *buf, size_t size)
{
	struct xml_memory *m = malloc(sizeof(*m));
	struct xml_reader *r;

	if (! m)
		return nullptr;
	m->buf = buf;
	m->size = size;
	m->pos = 0;
	r = xml_reader_open(memory_read, m);
	if (! r) {
		free(m);
		return nullptr;
	}
	r->source = m;
	return r;
}

void xml_reader_close(struct xml_reader *r)
{
	size_t i;

	if (! r)
		return;
	IXmlReader_Release(r->reader);
	for (i = 0; i < r->name_count; ++i) {
		free(r->names[i].wide);
		free(r->names[i].utf8);
	}
	free(r->names);
	free(r->value);
	free(r->attr);
	free(r->source);
	free(r);
}

/* The interned UTF-8 copy of the current node's qualified name. */
static const char *intern_name(struct xml_reader *r)
{
	const wchar_t *w;
	UINT len, i;
	struct xml_name *n;
	size_t cap = 0;

	if (FAILED(IXmlReader_GetQualifiedName(r->reader, &w, &len)))
		return nullptr;
	for (i = 0; i < r->name_count; ++i)
		if (r->names[i].len == len && ! wmemcmp(r->names[i].wide, w, len))
			return r->names[i].utf8;

	/* New entries start zeroed, so the table is always safe to free */
	n = _recalloc(r->names, r->name_count + 1, sizeof(*n));
	if (! n)
		return nullptr;
	r->names = n;
	n += r->name_count;
	n->wide = malloc(((size_t)len + 1) * sizeof(wchar_t));
	if (! n->wide || ! to_utf8(&n->utf8, &cap, w, len)) {
		free(n->wide);
		free(n->utf8);
		n->wide = nullptr;
		n->utf8 = nullptr;
		return nullptr;
	}
	memcpy(n->wide, w, len * sizeof(wchar_t));
	n->wide[len] = L'\0';
	n->len = len;
	++r->name_count;
	return n->utf8;
}

int xml_reader_next(struct xml_reader *r)
{
	HRESULT hr;

	for (;;) {
		hr = IXmlReader_Read(r->reader, &r->type);
		if (hr == S_FALSE)
			return 0;
		if (FAILED(hr))
			return -1;
		if (r->type != XmlNodeType_XmlDeclaration)
			break;
		/* Remember the declared encoding; the declaration itself is not a node to parse */
		if (IXmlReader_MoveToAttributeByName(r->reader, L"encoding", nullptr) == S_OK) {
			const wchar_t *w;
			UINT len;
			if (SUCCEEDED(IXmlReader_GetValue(r->reader, &w, &len)))
				WideCharToMultiByte(CP_UTF8, 0, w, len, r->encoding, sizeof(r->encoding) - 1, nullptr, nullptr);
		}
	}

	switch (r->type) {
	case XmlNodeType_Element:
	case XmlNodeType_EndElement:
	case XmlNodeType_ProcessingInstruction:
		r->name = intern_name(r);
		return r->name ? 1 : -1;
	case XmlNodeType_Comment:
		r->name = "#comment";
		return 1;
	case XmlNodeType_CDATA:
		r->name = "#cdata-section";
		return 1;
	default:
		r->name = "#text";
		return 1;
	}
}

int xml_reader_type(struct xml_reader *r)
{
	return (int)r->type;
}

const char *xml_reader_name(struct xml_reader *r)
{
	return r->name;
}

const char *xml_reader_value(struct xml_reader *r)
{
	const wchar_t *w;
	UINT len;

	if (FAILED(IXmlReader_GetValue(r->reader, &w, &len)))
		return nullptr;
	return to_utf8(&r->value, &r->value_cap, w, len);
}

bool xml_reader_is_empty(struct xml_reader *r)
{
	return r->type == XmlNodeType_Element && IXmlReader_IsEmptyElement(r->reader);
}

int xml_reader_depth(struct xml_reader *r)
{
	UINT depth;

	return SUCCEEDED(IXmlReader_GetDepth(r->reader, &depth)) ? (int)depth : -1;
}

const char *xml_reader_attribute(struct xml_reader *r, const char *name)
{
	wchar_t wname[64];
	const wchar_t *w;
	UINT len;
	const char *ret = nullptr;

	if (! MultiByteToWideChar(CP_UTF8, 0, name, -1, wname, ARRAYSIZE(wname)))
		return nullptr;
	if (IXmlReader_MoveToAttributeByName(r->reader, wname, nullptr) == S_OK &&
		SUCCEEDED(IXmlReader_GetValue(r->reader, &w, &len)))
		ret = to_utf8(&r->attr, &r->attr_cap, w, len);
	IXmlReader_MoveToElement(r->reader);
	return ret;
}

const char *xml_reader_encoding(struct xml_reader *r)
{
	return r->encoding[0] ? r->encoding : nullptr;
}

/* Append s (or its first len bytes), escaping markup characters if escape is set. */
static bool append(struct xml_buffer *b, const char *s, size_t len, bool escape)
{
	size_t i;

	if (! escape) {
		if (! grow(&b->data, &b->cap, b->len + len + 1))
			return false;
		memcpy(b->data + b->len, s, len);
		b->len += len;
		b->data[b->len] = '\0';
		return true;
	}
	for (i = 0; i < len; ++i) {
		const char *rep = s[i] == '&' ? "&amp;" : s[i] == '<' ? "&lt;" : s[i] == '>' ? "&gt;" :
			s[i] == '"' ? "&quot;" : nullptr;
		if (! append(b, rep ? rep : s + i, rep ? strlen(rep) : 1, false))
			return false;
	}
	return true;
}

static bool append_value(struct xml_reader *r, struct xml_buffer *b, bool escape)
{
	const char *v = xml_reader_value(r);

	return v && append(b, v, strlen(v), escape);
}

char *xml_reader_outer_xml(struct xml_reader *r)
{
	struct xml_buffer b = { 0 };
	int start = xml_reader_depth(r);
	bool ok = true, empty;
	HRESULT hr;

	do {
		switch (r->type) {
		case XmlNodeType_Element:
			empty = xml_reader_is_empty(r);
			ok = append(&b, "<", 1, false) && append(&b, r->name, strlen(r->name), false);
			for (hr = IXmlReader_MoveToFirstAttribute(r->reader); ok && hr == S_OK;
				hr = IXmlReader_MoveToNextAttribute(r->reader)) {
				const wchar_t *w;
				UINT len;
				char *qname = nullptr;
				size_t cap = 0;
				ok = SUCCEEDED(IXmlReader_GetQualifiedName(r->reader, &w, &len)) &&
					to_utf8(&qname, &cap, w, len) &&
					append(&b, " ", 1, false) && append(&b, qname, strlen(qname), false) &&
					append(&b, "=\"", 2, false) && append_value(r, &b, true) &&
					append(&b, "\"", 1, false);
				free(qname);
			}
			IXmlReader_MoveToElement(r->reader);
			ok = ok && append(&b, empty ? "/>" : ">", empty ? 2 : 1, false);
			if (empty && xml_reader_depth(r) == start)
				return ok ? b.data : (free(b.data), nullptr);
			break;
		case XmlNodeType_EndElement:
			ok = append(&b, "</", 2, false) && append(&b, r->name, strlen(r->name), false) &&
				append(&b, ">", 1, false);
			if (xml_reader_depth(r) == start)
				return ok ? b.data : (free(b.data), nullptr);
			break;
		case XmlNodeType_CDATA:
			ok = append(&b, "<![CDATA[", 9, false) && append_value(r, &b, false) &&
				append(&b, "]]>", 3, false);
			break;
		case XmlNodeType_Comment:
			ok = append(&b, "<!--", 4, false) && append_value(r, &b, false) &&
				append(&b, "-->", 3, false);
			break;
		case XmlNodeType_ProcessingInstruction:
			ok = append(&b, "<?", 2, false) && append(&b, r->name, strlen(r->name), false) &&
				append(&b, " ", 1, false) && append_value(r, &b, false) && append(&b, "?>", 2, false);
			break;
		default:
			ok = append_value(r, &b, true);
			break;
		}
	} while (ok && xml_reader_next(r) > 0);

	free(b.data);
	return nullptr;
}

/*
 * Writer
 */

struct xml_writer {
	IXmlWriter *writer;
	struct xml_stream *stream;
	wchar_t *name, *value;
	size_t name_cap, value_cap;
};

struct xml_writer *xml_writer_open(xml_write_fn write, void *ctx, bool indent)
{
	struct xml_writer *w = calloc(1, sizeof(*w));

	if (! w || ! (w->stream = stream_new(nullptr, write, ctx)) ||
		FAILED(CreateXmlWriter(&IID_IXmlWriter, (void **)&w->writer, nullptr))) {
		ltfsmsg(LTFS_ERR, "17007E");
		if (w)
			free(w->stream);
		free(w);
		return nullptr;
	}
	IXmlWriter_SetProperty(w->writer, XmlWriterProperty_Indent, indent);
	IXmlWriter_SetOutput(w->writer, (IUnknown *)&w->stream->iface);
	return w;
}

int xml_writer_close(struct xml_writer *w)
{
	int ret;

	if (! w)
		return 0;
	ret = FAILED(IXmlWriter_Flush(w->writer)) || w->stream->failed ? -1 : 0;
	IXmlWriter_Release(w->writer);
	ISequentialStream_Release(&w->stream->iface);
	free(w->name);
	free(w->value);
	free(w);
	return ret;
}

#define WNAME(w, s)  to_wide(&(w)->name, &(w)->name_cap, (s))
#define WVALUE(w, s) to_wide(&(w)->value, &(w)->value_cap, (s))

int xml_start_document(struct xml_writer *w)
{
	return FAILED(IXmlWriter_WriteStartDocument(w->writer, XmlStandalone_Omit)) ? -1 : 0;
}

int xml_end_document(struct xml_writer *w)
{
	return FAILED(IXmlWriter_WriteEndDocument(w->writer)) ? -1 : 0;
}

int xml_start_element(struct xml_writer *w, const char *name)
{
	const wchar_t *n = WNAME(w, name);

	return ! n || FAILED(IXmlWriter_WriteStartElement(w->writer, nullptr, n, nullptr)) ? -1 : 0;
}

int xml_end_element(struct xml_writer *w)
{
	return FAILED(IXmlWriter_WriteEndElement(w->writer)) ? -1 : 0;
}

int xml_write_element(struct xml_writer *w, const char *name, const char *value)
{
	const wchar_t *n = WNAME(w, name), *v = WVALUE(w, value);

	return ! n || ! v || FAILED(IXmlWriter_WriteElementString(w->writer, nullptr, n, nullptr, v)) ? -1 : 0;
}

int xml_write_format_element(struct xml_writer *w, const char *name, const char *fmt, ...)
{
	char stackbuf[128], *text = stackbuf;
	va_list ap;
	int len, ret;

	va_start(ap, fmt);
	len = vsnprintf(stackbuf, sizeof(stackbuf), fmt, ap);
	va_end(ap);
	if (len < 0)
		return -1;
	if ((size_t)len >= sizeof(stackbuf)) {
		va_start(ap, fmt);
		len = ltfs_vasprintf(&text, fmt, ap);
		va_end(ap);
		if (len < 0)
			return -1;
	}
	ret = xml_write_element(w, name, text);
	if (text != stackbuf)
		free(text);
	return ret;
}

int xml_write_attribute(struct xml_writer *w, const char *name, const char *value)
{
	const wchar_t *n = WNAME(w, name), *v = WVALUE(w, value);

	return ! n || ! v || FAILED(IXmlWriter_WriteAttributeString(w->writer, nullptr, n, nullptr, v)) ? -1 : 0;
}

int xml_write_string(struct xml_writer *w, const char *text)
{
	const wchar_t *v = WVALUE(w, text);

	return ! v || FAILED(IXmlWriter_WriteString(w->writer, v)) ? -1 : 0;
}

int xml_write_raw(struct xml_writer *w, const char *xml)
{
	const wchar_t *v = WVALUE(w, xml);

	return ! v || FAILED(IXmlWriter_WriteRaw(w->writer, v)) ? -1 : 0;
}

int xml_buffer_write(void *ctx, const char *buf, int len)
{
	return append(ctx, buf, (size_t)len, false) ? len : -1;
}
