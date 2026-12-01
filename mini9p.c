#include "mini9p.h"

#include "mini9p-errors.h"

#include <errno.h>
#include <string.h>

#define MIN_MSG_SIZE 217 /* walk */

#define MIN(a, b)    ((a) < (b) ? (a) : (b))
#define MAX(a, b)    ((a) > (b) ? (a) : (b))
#define OPEN_MODE(m) ((m) & 0x03)

#define SERVER_VERSION "9P2000"
#define MAXWELEM       16
#define NOFID          ((uint32_t) ~0)
#define M9P_UID        "none"
#define M9P_GID        "none"
#define M9P_MUID       "none"

enum {
	M9P_TVersion = 100,
	M9P_RVersion,
	M9P_TAuth = 102,
	M9P_RAuth,
	M9P_TAttach = 104,
	M9P_RAttach,
	M9P_TError = 106, /* illegal */
	M9P_RError,
	M9P_TFlush = 108,
	M9P_RFlush,
	M9P_TWalk = 110,
	M9P_RWalk,
	M9P_TOpen = 112,
	M9P_ROpen,
	M9P_TCreate = 114,
	M9P_RCreate,
	M9P_TRead = 116,
	M9P_RRead,
	M9P_TWrite = 118,
	M9P_RWrite,
	M9P_TClunk = 120,
	M9P_RClunk,
	M9P_TRemove = 122,
	M9P_RRemove,
	M9P_TStat = 124,
	M9P_RStat,
	M9P_TWStat = 126,
	M9P_RWStat
};


struct m9p_buffer {
	uint8_t *d;
	uint32_t size;
	uint32_t offset;
	int error;
};

static inline uint8_t *buffer_take(struct m9p_buffer *b, uint32_t count) {
	uint8_t *p;

	if (b->error)
		return NULL;

	if (b->offset > b->size || count > b->size - b->offset) {
		b->error = 1;
		return NULL;
	}

	p = b->d + b->offset;
	b->offset += count;

	return p;
}

static inline uint64_t read64(struct m9p_buffer *b) {
	const uint8_t *p = buffer_take(b, 8);

	if (!p)
		return 0;

	return ((uint64_t) p[0] << 0) |
	       ((uint64_t) p[1] << 8) |
	       ((uint64_t) p[2] << 16) |
	       ((uint64_t) p[3] << 24) |
	       ((uint64_t) p[4] << 32) |
	       ((uint64_t) p[5] << 40) |
	       ((uint64_t) p[6] << 48) |
	       ((uint64_t) p[7] << 56);
}

static inline uint32_t read32(struct m9p_buffer *b) {
	const uint8_t *p = buffer_take(b, 4);

	if (!p)
		return 0;

	return ((uint32_t) p[0] << 0) |
	       ((uint32_t) p[1] << 8) |
	       ((uint32_t) p[2] << 16) |
	       ((uint32_t) p[3] << 24);
}

static inline uint16_t read16(struct m9p_buffer *b) {
	const uint8_t *p = buffer_take(b, 2);

	if (!p)
		return 0;

	return ((uint16_t) p[0] << 0) |
	       ((uint16_t) p[1] << 8);
}

static inline uint8_t read8(struct m9p_buffer *b) {
	const uint8_t *p = buffer_take(b, 1);

	return p ? p[0] : 0;
}

static inline void write64(struct m9p_buffer *b, uint64_t v) {
	uint8_t *p = buffer_take(b, 8);

	if (!p)
		return;

	p[0] = (uint8_t) (v >> 0);
	p[1] = (uint8_t) (v >> 8);
	p[2] = (uint8_t) (v >> 16);
	p[3] = (uint8_t) (v >> 24);
	p[4] = (uint8_t) (v >> 32);
	p[5] = (uint8_t) (v >> 40);
	p[6] = (uint8_t) (v >> 48);
	p[7] = (uint8_t) (v >> 56);
}

static inline void write32(struct m9p_buffer *b, uint32_t v) {
	uint8_t *p = buffer_take(b, 4);

	if (!p)
		return;

	p[0] = (uint8_t) (v >> 0);
	p[1] = (uint8_t) (v >> 8);
	p[2] = (uint8_t) (v >> 16);
	p[3] = (uint8_t) (v >> 24);
}

static inline void write16(struct m9p_buffer *b, uint16_t v) {
	uint8_t *p = buffer_take(b, 2);

	if (!p)
		return;

	p[0] = (uint8_t) (v >> 0);
	p[1] = (uint8_t) (v >> 8);
}

static inline void write8(struct m9p_buffer *b, uint8_t v) {
	uint8_t *p = buffer_take(b, 1);

	if (p)
		p[0] = v;
}

static int cmp_str(const char *str, const char *data, uint16_t len) {
	size_t slen = strlen(str);
	int cmp = memcmp(str, data, MIN(slen, len));

	if (cmp)
		return cmp;

	return (slen > len) - (slen < len);
}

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
	p = buffer_take(buf, len);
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

static void write_stat(struct m9p_buffer *buf, struct m9p_node *node) {
	uint32_t size, start = buf->offset;
	buffer_take(buf, 2); /* size */
	write16(buf, /* type */ 0);
	write32(buf, /* dev */ 0);
	write_qid(buf, node);
	write32(buf, node->perm |
	                 ((uint32_t) node->type << 24));
	write32(buf, node->atime);
	write32(buf, node->mtime);
	write64(buf, 0 /* length */);
	write_str(buf, node->name);
	write_str(buf, M9P_UID);
	write_str(buf, M9P_GID);
	write_str(buf, M9P_MUID);

	size = buf->offset - start - 2;
	if (size > UINT16_MAX) {
		buf->error = 1;
		return;
	}
	buf->d[start] = (uint8_t) size;
	buf->d[start + 1] = (uint8_t) (size >> 8);
}

static uint16_t stat_size(struct m9p_node *node) {
	uint16_t size = 0;
	size += 2;                      /* size */
	size += 2;                      /* type */
	size += 4;                      /* dev */
	size += 13;                     /* qid */
	size += 4;                      /* perm */
	size += 4;                      /* atime */
	size += 4;                      /* mtime */
	size += 8;                      /* length */
	size += strlen(node->name) + 2; /* name */
	size += strlen(M9P_UID) + 2;    /* uid */
	size += strlen(M9P_GID) + 2;    /* gid */
	size += strlen(M9P_MUID) + 2;   /* muid */
	return size;
}

static char *read_str(struct m9p_buffer *b, uint16_t *size) {
	*size = read16(b);
	return (char *) buffer_take(b, *size);
}

int m9p_init(struct m9p *ctx, m9p_send_t send, m9p_time_t time, unsigned char *buf, uint32_t buf_size) {
	if (!ctx || !buf)
		return -EINVAL;
	if (buf_size < MIN_MSG_SIZE)
		return -ENOSPC;

	memset(ctx, 0, sizeof(*ctx));
	ctx->send = send;
	ctx->time = time;
	ctx->buf = buf;
	ctx->max_size = ctx->buf_size = buf_size;
	return 0;
}

static struct m9p_fid *m9p_get_fd(struct m9p *ctx, uint32_t fid, int create) {
	uint32_t left, right;
	struct m9p_fid *fd;

	left = 0;
	right = ctx->fid_size;
	while (left < right) {
		size_t mid = left + (right - left) / 2;

		if (ctx->fids[mid].fid < fid)
			left = mid + 1;
		else
			right = mid;
	}

	/* Return existing fd */
	if (left < ctx->fid_size && ctx->fids[left].fid == fid)
		return &ctx->fids[left];

	/* Check available capacity */
	if (!create || ctx->fid_size >= M9P_FID_MAX)
		return NULL;

	/* Shift subsequent entries */
	memmove(&ctx->fids[left + 1], &ctx->fids[left], (ctx->fid_size - left) * sizeof(*ctx->fids));
	ctx->fid_size++;

	/* Initialize new fd */
	fd = &ctx->fids[left];
	memset(fd, 0, sizeof(*fd));
	fd->fid = fid;

	return fd;
}

static void m9p_free_fd(struct m9p *ctx, struct m9p_fid *fd) {
	struct m9p_fid *end = ctx->fids + ctx->fid_size;

	memmove(fd, fd + 1, (end - (fd + 1)) * sizeof(*fd));
	ctx->fid_size--;
}

static int m9p_write(struct m9p *ctx, struct m9p_buffer *b) {
	return ctx->send(b->d, b->offset, ctx->userdata);
}

static struct m9p_buffer response_init(struct m9p *ctx, uint8_t type, uint16_t tag) {
	struct m9p_buffer b = { 0 };
	b.d = ctx->buf;
	b.size = ctx->max_size;

	buffer_take(&b, 4);
	write8(&b, type);
	write16(&b, tag);

	return b;
}

static int m9p_rshort(struct m9p *ctx, uint8_t type, uint32_t tag) {
	struct m9p_buffer b = response_init(ctx, type, tag);

	write_size_header(&b, 4);
	return m9p_write(ctx, &b);
}

static int m9p_rerror(struct m9p *ctx, uint16_t tag, const char *message) {
	struct m9p_buffer b = response_init(ctx, M9P_RError, tag);

	write_str(&b, message);
	write_size_header(&b, 4);
	return m9p_write(ctx, &b);
}

static int m9p_rversion(struct m9p *ctx, uint16_t tag, uint32_t msize, const char *version) {
	struct m9p_buffer b = response_init(ctx, M9P_RVersion, tag);

	write32(&b, msize);
	write_str(&b, version);
	write_size_header(&b, 4);
	return m9p_write(ctx, &b);
}

static int m9p_rattach(struct m9p *ctx, uint16_t tag, struct m9p_node *node) {
	struct m9p_buffer b = response_init(ctx, M9P_RAttach, tag);

	write_qid(&b, node);

	if (b.error) return m9p_rerror(ctx, tag, ERR_BADRBUF);
	write_size_header(&b, 4);
	return m9p_write(ctx, &b);
}

static int m9p_rwalk(struct m9p *ctx, uint16_t tag, uint16_t nrqid, struct m9p_node **rqid) {
	int i;
	struct m9p_buffer b = response_init(ctx, M9P_RWalk, tag);

	write16(&b, nrqid);
	for (i = 0; i < nrqid; i++)
		write_qid(&b, rqid[i]);

	if (b.error) return m9p_rerror(ctx, tag, ERR_BADRBUF);
	write_size_header(&b, 4);
	return m9p_write(ctx, &b);
}

static int m9p_ropen(struct m9p *ctx, uint16_t tag, struct m9p_node *qid, uint32_t iounit) {
	struct m9p_buffer b = response_init(ctx, M9P_ROpen, tag);

	write_qid(&b, qid);
	write32(&b, iounit);

	if (b.error) return m9p_rerror(ctx, tag, ERR_BADRBUF);
	write_size_header(&b, 4);
	return m9p_write(ctx, &b);
}

static int m9p_rread(struct m9p *ctx, uint16_t tag, uint32_t count) {
	struct m9p_buffer b = response_init(ctx, M9P_RRead, tag);

	write32(&b, count);
	/* written beforehand */ buffer_take(&b, count);

	if (b.error) return m9p_rerror(ctx, tag, ERR_BADRBUF);
	write_size_header(&b, 4);
	return m9p_write(ctx, &b);
}

static int m9p_rwrite(struct m9p *ctx, uint16_t tag, uint32_t count) {
	struct m9p_buffer b = response_init(ctx, M9P_RWrite, tag);

	write32(&b, count);

	if (b.error) return m9p_rerror(ctx, tag, ERR_BADRBUF);
	write_size_header(&b, 4);
	return m9p_write(ctx, &b);
}

static int m9p_rstat(struct m9p *ctx, uint16_t tag, struct m9p_node *node) {
	struct m9p_buffer b = response_init(ctx, M9P_RStat, tag);

	write16(&b, stat_size(node));
	write_stat(&b, node);

	if (b.error) return m9p_rerror(ctx, tag, ERR_BADRBUF);
	write_size_header(&b, 4);
	return m9p_write(ctx, &b);
}

static inline uint32_t m9p_now(struct m9p *ctx) {
	return ctx->time ? ctx->time(ctx->userdata) : 0;
}

static int check_open_perm(struct m9p_node *node, uint8_t mode) {
	uint32_t perm;
	switch (mode & 0x3) {
		case M9P_OEAD:
			perm = 04;
			break;
		case M9P_OWRITE:
			perm = 02;
			break;
		case M9P_ORDWR:
			perm = 06;
			break;
		case M9P_OEXEC:
			perm = 01;
			break;
	};
	if (mode & M9P_OTRUNC)
		perm |= 02;

	return (node->perm & perm) == perm;
}

uint32_t m9p_feed(struct m9p *ctx, uint8_t *buf, uint32_t buf_size) {
	uint8_t type;
	uint16_t tag;

	struct m9p_buffer b = { 0 };
	b.d = buf;
	b.size = buf_size;

	if (buf_size < 7)
		/* wait for more data */
		return 0;

	b.size = read32(&b);
	type = read8(&b);
	tag = read16(&b);

	if (b.size > buf_size)
		/* wait for more data */
		return 0;

	switch (type) {
		case M9P_TVersion: {
			uint32_t msize, rmsize;
			uint16_t versionlen;
			char *version;
			const char *rversion = SERVER_VERSION;

			msize = read32(&b);
			version = read_str(&b, &versionlen);
			if (b.error) {
				m9p_rerror(ctx, tag, ERR_BADBUF);
				return b.size;
			}
			if (b.offset != b.size) {
				m9p_rerror(ctx, tag, ERR_DATALEFT);
				return b.size;
			}

			if (versionlen < 2 || version[0] != '9' || version[1] != 'P')
				rversion = "unknown";
			ctx->max_size = rmsize = MIN(ctx->buf_size, msize);

			m9p_rversion(ctx, tag, rmsize, rversion);
			return b.size;
		}
		case M9P_TAuth:
			/* don't care */
			m9p_rerror(ctx, tag, ERR_NOAUTH);
			return b.size;

		case M9P_TAttach: {
			uint32_t fid, afid;
			uint16_t unamelen, anamelen;
			char *uname, *aname;
			struct m9p_fid *fd;

			(void) uname, (void) aname;
			(void) unamelen, (void) anamelen;

			fid = read32(&b);
			afid = read32(&b);
			uname = read_str(&b, &unamelen);
			aname = read_str(&b, &anamelen);
			if (b.error) {
				m9p_rerror(ctx, tag, ERR_BADBUF);
				return b.size;
			}
			if (b.offset != b.size) {
				m9p_rerror(ctx, tag, ERR_DATALEFT);
				return b.size;
			}

			if (afid != NOFID) {
				m9p_rerror(ctx, tag, ERR_NOAUTH);
				return b.size;
			}
			if (!ctx->root) {
				m9p_rerror(ctx, tag, ERR_NOENT);
				return b.size;
			}

			fd = m9p_get_fd(ctx, fid, 1);
			if (!fd) {
				m9p_rerror(ctx, tag, ERR_NOFIDS);
				return b.size;
			}
			if (fd->node) {
				m9p_rerror(ctx, tag, ERR_FIDUSED);
				return b.size;
			}
			fd->node = ctx->root;
			fd->open = M9P_OCLOSED;

			m9p_rattach(ctx, tag, fd->node);
			return b.size;
		}

		case M9P_TFlush:
			m9p_rshort(ctx, M9P_RFlush, tag);
			return b.size;

		case M9P_TWalk: {
			uint32_t fid, newfid;
			uint16_t nwname, i;
			uint16_t wnamelen;
			const char *wname;

			struct m9p_fid *fd, *newfd;
			struct m9p_node *node, *child, *rqid[MAXWELEM];
			uint16_t nrqid;
			const char *err = NULL;
			int cmp;

			fid = read32(&b);
			newfid = read32(&b);
			nwname = read16(&b);

			if (b.error) {
				m9p_rerror(ctx, tag, ERR_BADBUF);
				return b.size;
			}
			if (nwname > MAXWELEM) {
				m9p_rerror(ctx, tag, ERR_OVERFLOW);
				return b.size;
			}

			fd = m9p_get_fd(ctx, fid, 0);
			if (!fd || !fd->node) {
				m9p_rerror(ctx, tag, ERR_BADFID);
				return b.size;
			}

			if (nwname > 0 && !(fd->node->type & M9P_QDIR)) {
				m9p_rerror(ctx, tag, ERR_NOTDIR);
				return b.size;
			}

			/* Check newfid without allocating it. */
			if (fid != newfid && m9p_get_fd(ctx, newfid, 0)) {
				m9p_rerror(ctx, tag, ERR_FIDUSED);
				return b.size;
			}

			node = fd->node;
			nrqid = 0;

			for (i = 0; i < nwname; i++) {
				wname = read_str(&b, &wnamelen);

				if (b.error)
					break;

				/* Continue decoding after a failed walk. */
				if (err)
					continue;

				if (!(node->type & M9P_QDIR)) {
					err = ERR_NOTDIR;
					continue;
				}

				if (wnamelen == 2 && memcmp(wname, "..", 2) == 0) {
					if (node->parent)
						node = node->parent;
				} else {
					for (child = node->child;
					     child != NULL;
					     child = child->sibling) {
						cmp = cmp_str(child->name, wname, wnamelen);

						if (cmp == 0)
							break;

						if (cmp > 0) {
							child = NULL;
							break;
						}
					}

					if (child == NULL) {
						err = ERR_NOENT;
						continue;
					}

					node = child;
				}

				rqid[nrqid++] = node;
			}

			if (b.error) {
				m9p_rerror(ctx, tag, ERR_BADBUF);
				return b.size;
			}
			if (b.offset != b.size) {
				m9p_rerror(ctx, tag, ERR_DATALEFT);
				return b.size;
			}

			/* No successful pathname elements. */
			if (err && nrqid == 0) {
				m9p_rerror(ctx, tag, err);
				return b.size;
			}

			/* Commit only after a complete walk. */
			if (nrqid == nwname) {
				newfd = m9p_get_fd(ctx, newfid, 1);
				if (!newfd) {
					m9p_rerror(ctx, tag, ERR_NOFIDS);
					return b.size;
				}

				newfd->node = node;
				newfd->open = M9P_OCLOSED;
			}

			m9p_rwalk(ctx, tag, nrqid, rqid);
			return b.size;
		}

		case M9P_TOpen: {
			uint32_t fid;
			uint8_t mode;

			struct m9p_fid *fd;
			const char *err;

			fid = read32(&b);
			mode = read8(&b);
			if (b.error) {
				m9p_rerror(ctx, tag, ERR_BADBUF);
				return b.size;
			}
			if (b.offset != b.size) {
				m9p_rerror(ctx, tag, ERR_DATALEFT);
				return b.size;
			}

			fd = m9p_get_fd(ctx, fid, 0);
			if (!fd) {
				m9p_rerror(ctx, tag, ERR_NOENT);
				return b.size;
			}
			if (!fd->node) {
				m9p_rerror(ctx, tag, ERR_BADFID);
				return b.size;
			}
			if (!check_open_perm(fd->node, mode)) {
				m9p_rerror(ctx, tag, ERR_PERM);
				return b.size;
			}

			fd->node->atime = m9p_now(ctx);
			fd->open = mode;
			if (fd->node->api->open) {
				err = fd->node->api->open(fd, mode);
				if (err != NULL) {
					m9p_rerror(ctx, tag, err);
					return b.size;
				}
			}
			m9p_ropen(ctx, tag, fd->node, 0);
			return b.size;
		}

		case M9P_TClunk: {
			uint32_t fid;

			struct m9p_fid *fd;
			const char *err;

			fid = read32(&b);
			if (b.error) {
				m9p_rerror(ctx, tag, ERR_BADBUF);
				return b.size;
			}
			if (b.offset != b.size) {
				m9p_rerror(ctx, tag, ERR_DATALEFT);
				return b.size;
			}

			fd = m9p_get_fd(ctx, fid, 0);
			if (!fd) {
				m9p_rerror(ctx, tag, ERR_NOENT);
				return b.size;
			}
			if (!fd->node) {
				m9p_rerror(ctx, tag, ERR_BADFID);
				return b.size;
			}
			if (fd->node->api->clunk) {
				err = fd->node->api->clunk(fd);
				if (err != NULL) {
					m9p_rerror(ctx, tag, err);
					return b.size;
				}
			}

			m9p_free_fd(ctx, fd);
			m9p_rshort(ctx, M9P_RClunk, tag);
			return b.size;
		}

		case M9P_TRead: {
			uint32_t fid, count, rcount = 0;
			uint64_t offset;

			struct m9p_fid *fd;
			const char *err;

			fid = read32(&b);
			offset = read64(&b);
			count = read32(&b);
			if (b.error) {
				m9p_rerror(ctx, tag, ERR_BADBUF);
				return b.size;
			}
			if (b.offset != b.size) {
				m9p_rerror(ctx, tag, ERR_DATALEFT);
				return b.size;
			}

			fd = m9p_get_fd(ctx, fid, 0);
			if (!fd) {
				m9p_rerror(ctx, tag, ERR_NOENT);
				return b.size;
			}
			if (!fd->node) {
				m9p_rerror(ctx, tag, ERR_BADFID);
				return b.size;
			}
			if (fd->open == M9P_OCLOSED) {
				m9p_rerror(ctx, tag, ERR_NOTOPEN);
				return b.size;
			}
			if (OPEN_MODE(fd->open) == M9P_OWRITE) {
				m9p_rerror(ctx, tag, ERR_PERM);
				return b.size;
			}
			if (!fd->node->api->read) {
				m9p_rerror(ctx, tag, ERR_NOSUP);
				return b.size;
			}
			fd->node->atime = m9p_now(ctx);
			err = fd->node->api->read(fd, offset, MIN(count, ctx->max_size - 11), ctx->buf + 11, &rcount);
			if (err != NULL) {
				m9p_rerror(ctx, tag, err);
				return b.size;
			}
			m9p_rread(ctx, tag, rcount);
			return b.size;
		}

		case M9P_TWrite: {
			uint32_t fid, count, rcount = 0;
			uint64_t offset;
			uint8_t *data;

			struct m9p_fid *fd;
			const char *err;

			fid = read32(&b);
			offset = read64(&b);
			count = read32(&b);
			data = buffer_take(&b, count);
			if (b.error) {
				m9p_rerror(ctx, tag, ERR_BADBUF);
				return b.size;
			}
			if (b.offset != b.size) {
				m9p_rerror(ctx, tag, ERR_DATALEFT);
				return b.size;
			}

			fd = m9p_get_fd(ctx, fid, 0);
			if (!fd) {
				m9p_rerror(ctx, tag, ERR_NOENT);
				return b.size;
			}
			if (!fd->node) {
				m9p_rerror(ctx, tag, ERR_BADFID);
				return b.size;
			}
			if (fd->open == M9P_OCLOSED) {
				m9p_rerror(ctx, tag, ERR_NOTOPEN);
				return b.size;
			}
			if (OPEN_MODE(fd->open) != M9P_OWRITE && OPEN_MODE(fd->open) != M9P_ORDWR) {
				m9p_rerror(ctx, tag, ERR_PERM);
				return b.size;
			}

			if (!fd->node->api->write) {
				m9p_rerror(ctx, tag, ERR_NOSUP);
				return b.size;
			}

			err = fd->node->api->write(fd, offset, data, count, &rcount);
			if (err != NULL) {
				m9p_rerror(ctx, tag, err);
				return b.size;
			}
			m9p_rwrite(ctx, tag, rcount);
			return b.size;
		}

		case M9P_TStat: {
			uint32_t fid;

			struct m9p_fid *fd;

			fid = read32(&b);
			if (b.error) {
				m9p_rerror(ctx, tag, ERR_BADBUF);
				return b.size;
			}
			if (b.offset != b.size) {
				m9p_rerror(ctx, tag, ERR_DATALEFT);
				return b.size;
			}

			fd = m9p_get_fd(ctx, fid, 0);
			if (!fd) {
				m9p_rerror(ctx, tag, ERR_NOENT);
				return b.size;
			}
			if (!fd->node) {
				m9p_rerror(ctx, tag, ERR_BADFID);
				return b.size;
			}

			m9p_rstat(ctx, tag, fd->node);
			return b.size;
		}

		case M9P_TWStat: {
			uint32_t fid;
			uint16_t nstat, statlen, len;
			uint32_t mode, atime, mtime;
			uint64_t length;

			struct m9p_fid *fd;
			int changed = 0;

			fid = read32(&b);
			nstat = read16(&b);

			if (b.error || nstat != b.size - b.offset) {
				m9p_rerror(ctx, tag, ERR_BADBUF);
				return b.size;
			}
			statlen = read16(&b);
			if (b.error || statlen != b.size - b.offset) {
				m9p_rerror(ctx, tag, ERR_BADBUF);
				return b.size;
			}

			/* Fields that cannot be modified. */
			changed |= read16(&b) != UINT16_MAX; /* type */
			changed |= read32(&b) != UINT32_MAX; /* dev */
			changed |= read8(&b) != UINT8_MAX;   /* qid.type */
			changed |= read32(&b) != UINT32_MAX; /* qid.version */
			changed |= read64(&b) != UINT64_MAX; /* qid.path */
			mode = read32(&b);
			atime = read32(&b);
			mtime = read32(&b);
			length = read64(&b);
			changed |= mode != UINT32_MAX;
			changed |= atime != UINT32_MAX;
			changed |= mtime != UINT32_MAX;
			read_str(&b, &len); /* name */
			changed |= len != 0;
			read_str(&b, &len); /* uid */
			changed |= len != 0;
			read_str(&b, &len); /* gid */
			changed |= len != 0;
			read_str(&b, &len); /* muid */
			changed |= len != 0;

			if (b.error) {
				m9p_rerror(ctx, tag, ERR_BADBUF);
				return b.size;
			}
			if (b.offset != b.size) {
				m9p_rerror(ctx, tag, ERR_DATALEFT);
				return b.size;
			}

			fd = m9p_get_fd(ctx, fid, 0);
			if (!fd || !fd->node) {
				m9p_rerror(ctx, tag, ERR_BADFID);
				return b.size;
			}

			/* Metadata changes are not supported. */
			if (changed) {
				m9p_rerror(ctx, tag, ERR_NOSUP);
				return b.size;
			}

			/* Virtual files always have a length of zero. */
			if (length != UINT64_MAX) {
				if (length != 0) {
					m9p_rerror(ctx, tag, ERR_NOSUP);
					return b.size;
				}

				if (fd->node->type & M9P_QDIR) {
					m9p_rerror(ctx, tag, ERR_ISDIR);
					return b.size;
				}

				if (!(fd->node->perm & 02)) {
					m9p_rerror(ctx, tag, ERR_PERM);
					return b.size;
				}
			}

			m9p_rshort(ctx, M9P_RWStat, tag);
			return b.size;
		}

		default:
			m9p_rerror(ctx, tag, ERR_NOSUP);
			return b.size;
	}
}

const char *dir_read(struct m9p_fid *fd, uint64_t offset, uint32_t count, uint8_t *data, uint32_t *read) {
	struct m9p_node *node = fd->node, *child;
	uint16_t statsz;
	struct m9p_buffer b = { 0 };
	b.d = data;
	b.size = count;

	for (child = node->child; child != NULL; child = child->sibling) {
		statsz = stat_size(child);
		if (offset > 0) {
			if (offset < statsz)
				/* partial read */
				return ERR_IO;

			offset -= statsz;
			continue;
		}
		if (statsz > count - b.offset)
			break;

		write_stat(&b, child);
	}
	if (offset)
		return ERR_IO;
	if (b.error)
		return ERR_BADRBUF;
	*read = b.offset;
	return NULL;
}

static const struct m9p_node_api dir_api = {
	0, /* open */
	0, /* clunk */
	dir_read,
	0 /* write */
};

static int insert_sibling(struct m9p_node **head, struct m9p_node *node) {
	int cmp;

	while (*head) {
		cmp = strcmp((*head)->name, node->name);
		if (cmp == 0)
			return -EEXIST;
		if (cmp > 0)
			break;

		head = &(*head)->sibling;
	}

	node->sibling = *head;
	*head = node;

	return 0;
}

static int init_node(struct m9p *ctx, struct m9p_node *dir, const char *name, uint32_t perm, unsigned char qid_type, const struct m9p_node_api *api, struct m9p_node *dest) {
	int ret;

	if (!ctx || !name || !api || !dest)
		return -EINVAL;
	if (dir && dir->ctx != ctx)
		return -EINVAL;
	if (dir && !(dir->type & M9P_QDIR))
		return -ENOTDIR;

	if (!*name || strchr(name, '/') ||
	    strcmp(name, ".") == 0 ||
	    strcmp(name, "..") == 0)
		return -EINVAL;

	if (strlen(name) >= sizeof(dest->name))
		return -ENAMETOOLONG;

	memset(dest, 0, sizeof(*dest));

	dest->ctx = ctx;
	dest->parent = dir;
	dest->perm = perm;
	dest->type = qid_type;
	dest->atime = dest->mtime = m9p_now(ctx);
	dest->api = api;

	strcpy(dest->name, name);

	dest->path = ctx->path_head;

	ret = insert_sibling(
	    dir ? &dir->child : &ctx->root,
	    dest);

	if (ret == 0)
		ctx->path_head++;

	return ret;
}

int m9p_mkdir(struct m9p *ctx, struct m9p_node *dir, const char *name, uint32_t perm, struct m9p_node *dest) {
	return init_node(ctx, dir, name, perm, M9P_QDIR, &dir_api, dest);
}

int m9p_mkfile(struct m9p *ctx, struct m9p_node *dir, const char *name, uint32_t perm, const struct m9p_node_api *api, struct m9p_node *dest) {
	return init_node(ctx, dir, name, perm, M9P_QFILE, api, dest);
}

void m9p_modified(struct m9p *ctx, struct m9p_node *node) {
	if (node->version_incr) {
		node->version++;
		node->version_incr = 0;
	}
	node->mtime = m9p_now(ctx);
}
