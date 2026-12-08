#include "mini9p-buffer.h"
#include "mini9p-defs.h"
#include "mini9p-errors.h"
#include "mini9p-internal.h"

#include <mini9p.h>
#include <string.h>

static void write_qid(struct m9p_buffer *buf, struct m9p_node *node) {
	write8(buf, node->type);
	write32(buf, node->version);
	write64(buf, node->path);
	node->version_incr = 1;
}

static void write_str(struct m9p_buffer *buf, const char *str) {
	uint8_t *p;
	uint16_t len = strlen(str);

	write16(buf, len);
	p = take(buf, len);
	if (!p)
		return;
	memcpy(p, str, len);
}

static void write_size_header(struct m9p_buffer *buf, int type) {
	uint8_t *p = buf->d;
	uint32_t v = buf->offset;

	p[0] = (uint8_t) (v >> 0);
	if (type > 1) {
		p[1] = (uint8_t) (v >> 8);
	}
	if (type > 2) {
		p[2] = (uint8_t) (v >> 16);
		p[3] = (uint8_t) (v >> 24);
	}
}

uint16_t fill_stat(struct m9p_node *node, struct m9p_stat *stat) {
	uint16_t size;

	memset(stat, 0, sizeof(*stat));
	stat->node = node;
	stat->perm = node->perm | ((uint32_t) node->type << 24);
	stat->atime = node->atime;
	stat->mtime = node->mtime;
	stat->name = node->name;
	stat->uid = M9P_UID;
	stat->gid = M9P_GID;
	stat->muid = M9P_MUID;

	if (node->api->stat)
		node->api->stat(stat);

	size = 41;
	size += strlen(stat->name) + 2;
	size += strlen(stat->uid) + 2;
	size += strlen(stat->gid) + 2;
	size += strlen(stat->muid) + 2;
	return size;
}

void write_stat(struct m9p_buffer *buf, struct m9p_stat *stat) {
	uint32_t size, start = buf->offset;
	take(buf, 2); /* size */
	write16(buf, stat->type);
	write32(buf, stat->dev);
	write_qid(buf, stat->node);
	write32(buf, stat->perm);
	write32(buf, stat->atime);
	write32(buf, stat->mtime);
	write64(buf, stat->length);
	write_str(buf, stat->name);
	write_str(buf, stat->uid);
	write_str(buf, stat->gid);
	write_str(buf, stat->muid);

	size = buf->offset - start - 2;
	if (size > UINT16_MAX) {
		buf->error = 1;
		return;
	}
	buf->d[start] = (uint8_t) size;
	buf->d[start + 1] = (uint8_t) (size >> 8);
}

static void m9p_write(struct m9p *ctx, struct m9p_buffer *b) {
	ctx->send(b->d, b->offset, ctx->userdata);
}

void m9p_send_error(struct m9p *ctx, uint16_t tagnum, const char *message) {
	struct m9p_buffer b = { 0 };
	b.d = ctx->buf;
	b.size = ctx->msize;

	take(&b, 4);
	write8(&b, M9P_RError);
	write16(&b, tagnum);
	write_str(&b, message);
	write_size_header(&b, 4);
	m9p_write(ctx, &b);
}

static struct m9p_buffer response_init(uint8_t type, struct m9p_tag *tag) {
	struct m9p_buffer b = { 0 };
	b.d = tag->ctx->buf;
	b.size = tag->ctx->msize;

	take(&b, 4);
	write8(&b, type);
	write16(&b, tag->tag);
	return b;
}

static void response_finish(struct m9p_tag *tag, struct m9p_buffer *b) {
	struct m9p *ctx = tag->ctx;

	if (b->error) {
		m9p_rerror(tag, ERR_BADRBUF);
		return;
	}

	write_size_header(b, 4);
	m9p_write(ctx, b);
	if (tag->flushed) {
		for (uint32_t i = 0; i < M9P_TAG_MAX; i++) {
			if (ctx->tags[i].ctx && ctx->tags[i].flush_target == tag)
				m9p_rflush(&ctx->tags[i]);
		}
	}
	m9p_free_tag(tag);
}

void m9p_rerror(struct m9p_tag *tag, const char *message) {
	struct m9p_buffer b = response_init(M9P_RError, tag);
	write_str(&b, message);
	response_finish(tag, &b);
}

static void m9p_rshort(uint8_t type, struct m9p_tag *tag) {
	struct m9p_buffer b = response_init(type, tag);
	response_finish(tag, &b);
}

void m9p_rclunk(struct m9p_tag *tag) {
	m9p_rshort(M9P_RClunk, tag);
}

void m9p_rflush(struct m9p_tag *tag) {
	m9p_rshort(M9P_RFlush, tag);
}

void m9p_rwstat(struct m9p_tag *tag) {
	m9p_rshort(M9P_RWStat, tag);
}

void m9p_rversion(struct m9p_tag *tag, uint32_t msize, const char *version) {
	struct m9p_buffer b = response_init(M9P_RVersion, tag);

	write32(&b, msize);
	write_str(&b, version);
	response_finish(tag, &b);
}

void m9p_rattach(struct m9p_tag *tag) {
	struct m9p_buffer b = response_init(M9P_RAttach, tag);

	if (!tag->fid || !tag->fid->node) {
		m9p_rerror(tag, ERR_BADFID);
		return;
	}

	write_qid(&b, tag->fid->node);
	response_finish(tag, &b);
}

void m9p_rwalk(struct m9p_tag *tag, uint16_t nrqid, struct m9p_node **rqid) {
	int i;
	struct m9p_buffer b = response_init(M9P_RWalk, tag);

	write16(&b, nrqid);
	for (i = 0; i < nrqid; i++)
		write_qid(&b, rqid[i]);

	response_finish(tag, &b);
}

void m9p_ropen(struct m9p_tag *tag, uint32_t iounit) {
	struct m9p_buffer b = response_init(M9P_ROpen, tag);

	if (!tag->fid || !tag->fid->node) {
		m9p_rerror(tag, ERR_BADFID);
		return;
	}

	write_qid(&b, tag->fid->node);
	write32(&b, iounit);
	response_finish(tag, &b);
}

void m9p_rread(struct m9p_tag *tag, const uint8_t *data, uint32_t count) {
	struct m9p_buffer b = response_init(M9P_RRead, tag);

	write32(&b, count);
	if (count > 0) {
		uint8_t *p = take(&b, count);
		if (!p) {
			m9p_rerror(tag, ERR_BADRBUF);
			return;
		}
		memcpy(p, data, count);
	}
	response_finish(tag, &b);
}

void m9p_rwrite(struct m9p_tag *tag, uint32_t count) {
	struct m9p_buffer b = response_init(M9P_RWrite, tag);

	write32(&b, count);
	response_finish(tag, &b);
}

void m9p_rstat(struct m9p_tag *tag) {
	struct m9p_stat stat;
	uint16_t statsz;
	struct m9p_buffer b = response_init(M9P_RStat, tag);

	if (!tag->fid || !tag->fid->node) {
		m9p_rerror(tag, ERR_BADFID);
		return;
	}

	statsz = fill_stat(tag->fid->node, &stat);
	write16(&b, statsz);
	write_stat(&b, &stat);
	response_finish(tag, &b);
}
