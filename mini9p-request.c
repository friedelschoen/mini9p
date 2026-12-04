#include "mini9p-buffer.h"
#include "mini9p-defs.h"
#include "mini9p-internal.h"

#include <errno.h>
#include <mini9p-errors.h>
#include <mini9p.h>
#include <stddef.h>
#include <string.h>


static int cmp_str(const char *str, const char *data, uint16_t len) {
	size_t slen = strlen(str);
	int cmp = memcmp(str, data, MIN(slen, len));

	if (cmp)
		return cmp;

	return (slen > len) - (slen < len);
}

static char *read_str(struct m9p_buffer *b, uint16_t *size) {
	*size = read16(b);
	return (char *) take(b, *size);
}


static int check_open_perm(struct m9p_node *node, uint8_t mode) {
	uint32_t perm;
	switch (mode & 0x3) {
		case M9P_OREAD:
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
	uint16_t tagnum;

	struct m9p_tag *tag;
	struct m9p_buffer b = { 0 };
	b.d = buf;
	b.size = buf_size;

	if (buf_size < 7)
		/* wait for more data */
		return 0;

	b.size = read32(&b);
	type = read8(&b);
	tagnum = read16(&b);

	if (b.size > buf_size)
		/* wait for more data */
		return 0;

	tag = m9p_get_tag(ctx, tagnum, 1);
	if (!tag) {
		m9p_send_error(ctx, tagnum, ERR_NOTAGS);
		return b.size;
	}
	if (tag->type != 0) {
		m9p_send_error(ctx, tagnum, ERR_TAGUSED);
		return b.size;
	}
	tag->type = type;

	switch (type) {
		case M9P_TVersion: {
			uint32_t msize, rmsize;
			uint16_t versionlen;
			char *version;
			const char *rversion = SERVER_VERSION;

			msize = read32(&b);
			version = read_str(&b, &versionlen);
			if (b.error) {
				m9p_rerror(tag, ERR_BADBUF);
				return b.size;
			}
			if (b.offset != b.size) {
				m9p_rerror(tag, ERR_DATALEFT);
				return b.size;
			}

			if (versionlen < 2 || version[0] != '9' || version[1] != 'P')
				rversion = "unknown";
			ctx->msize = rmsize = MIN(ctx->buf_size, msize);

			m9p_rversion(tag, rmsize, rversion);
			return b.size;
		}
		case M9P_TAuth:
			/* don't care */
			m9p_rerror(tag, ERR_NOAUTH);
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
				m9p_rerror(tag, ERR_BADBUF);
				return b.size;
			}
			if (b.offset != b.size) {
				m9p_rerror(tag, ERR_DATALEFT);
				return b.size;
			}

			if (afid != NOFID) {
				m9p_rerror(tag, ERR_NOAUTH);
				return b.size;
			}
			if (!ctx->root) {
				m9p_rerror(tag, ERR_NOENT);
				return b.size;
			}

			fd = m9p_get_fid(ctx, fid, 1);
			if (!fd) {
				m9p_rerror(tag, ERR_NOFIDS);
				return b.size;
			}
			if (fd->node) {
				m9p_rerror(tag, ERR_FIDUSED);
				return b.size;
			}
			fd->node = ctx->root;
			fd->open = M9P_OCLOSED;

			m9p_rattach(tag, fd->node);
			return b.size;
		}

		case M9P_TFlush: {
			uint16_t oldtagnum;
			struct m9p_tag *oldtag = NULL;

			oldtagnum = read16(&b);
			if (b.error) {
				m9p_rerror(tag, ERR_BADBUF);
				return b.size;
			}
			if (b.offset != b.size) {
				m9p_rerror(tag, ERR_DATALEFT);
				return b.size;
			}

			oldtag = m9p_get_tag(ctx, oldtagnum, 0);
			if (oldtag || oldtag == tag) {
				tag->flush_target = oldtag;
				oldtag->flushed = 1;
				if (oldtag->fid && oldtag->fid->node && oldtag->fid->node->api->flush) {
					/* do we have some references left? */
					oldtag->fid->node->api->flush(oldtag);
				}
			} else {
				m9p_rflush(tag);
			}
			return b.size;
		}

		case M9P_TWalk: {
			uint32_t fid, newfid;
			uint16_t nwname, i;
			uint16_t wnamelen;
			const char *wname;

			struct m9p_fid *newfd;
			struct m9p_node *node, *child, *rqid[MAXWELEM];
			uint16_t nrqid;
			const char *err = NULL;
			int cmp;

			fid = read32(&b);
			newfid = read32(&b);
			nwname = read16(&b);

			if (b.error) {
				m9p_rerror(tag, ERR_BADBUF);
				return b.size;
			}
			if (nwname > MAXWELEM) {
				m9p_rerror(tag, ERR_OVERFLOW);
				return b.size;
			}

			tag->fid = m9p_get_fid(ctx, fid, 0);
			if (!tag->fid || !tag->fid->node) {
				m9p_rerror(tag, ERR_BADFID);
				return b.size;
			}

			if (nwname > 0 && !(tag->fid->node->type & M9P_QDIR)) {
				m9p_rerror(tag, ERR_NOTDIR);
				return b.size;
			}

			/* Check newfid without allocating it. */
			if (fid != newfid && m9p_get_fid(ctx, newfid, 0)) {
				m9p_rerror(tag, ERR_FIDUSED);
				return b.size;
			}

			node = tag->fid->node;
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
				m9p_rerror(tag, ERR_BADBUF);
				return b.size;
			}
			if (b.offset != b.size) {
				m9p_rerror(tag, ERR_DATALEFT);
				return b.size;
			}

			/* No successful pathname elements. */
			if (err && nrqid == 0) {
				m9p_rerror(tag, err);
				return b.size;
			}

			/* Commit only after a complete walk. */
			if (nrqid == nwname) {
				newfd = m9p_get_fid(ctx, newfid, 1);
				if (!newfd) {
					m9p_rerror(tag, ERR_NOFIDS);
					return b.size;
				}

				newfd->node = node;
				newfd->open = M9P_OCLOSED;
			}

			m9p_rwalk(tag, nrqid, rqid);
			return b.size;
		}

		case M9P_TOpen: {
			uint32_t fid;
			uint8_t mode;

			fid = read32(&b);
			mode = read8(&b);
			if (b.error) {
				m9p_rerror(tag, ERR_BADBUF);
				return b.size;
			}
			if (b.offset != b.size) {
				m9p_rerror(tag, ERR_DATALEFT);
				return b.size;
			}

			tag->fid = m9p_get_fid(ctx, fid, 0);
			if (!tag->fid) {
				m9p_rerror(tag, ERR_NOENT);
				return b.size;
			}
			if (!tag->fid->node) {
				m9p_rerror(tag, ERR_BADFID);
				return b.size;
			}
			if (!check_open_perm(tag->fid->node, mode)) {
				m9p_rerror(tag, ERR_PERM);
				return b.size;
			}

			tag->fid->node->atime = m9p_now(ctx);
			tag->fid->open = mode;
			if (tag->fid->node->api->open) {
				tag->fid->node->api->open(tag, mode);
			} else {
				m9p_ropen(tag, 0);
			}
			return b.size;
		}

		case M9P_TClunk: {
			uint32_t fid;

			fid = read32(&b);
			if (b.error) {
				m9p_rerror(tag, ERR_BADBUF);
				return b.size;
			}
			if (b.offset != b.size) {
				m9p_rerror(tag, ERR_DATALEFT);
				return b.size;
			}

			tag->fid = m9p_get_fid(ctx, fid, 0);
			if (!tag->fid) {
				m9p_rerror(tag, ERR_NOENT);
				return b.size;
			}
			if (!tag->fid->node) {
				m9p_rerror(tag, ERR_BADFID);
				return b.size;
			}
			if (tag->fid->node->api->clunk) {
				tag->fid->node->api->clunk(tag);
			} else {
				m9p_rclunk(tag);
			}
			return b.size;
		}

		case M9P_TRead: {
			uint32_t fid, count;
			uint64_t offset;

			fid = read32(&b);
			offset = read64(&b);
			count = read32(&b);
			if (b.error) {
				m9p_rerror(tag, ERR_BADBUF);
				return b.size;
			}
			if (b.offset != b.size) {
				m9p_rerror(tag, ERR_DATALEFT);
				return b.size;
			}

			tag->fid = m9p_get_fid(ctx, fid, 0);
			if (!tag->fid) {
				m9p_rerror(tag, ERR_NOENT);
				return b.size;
			}
			if (!tag->fid->node) {
				m9p_rerror(tag, ERR_BADFID);
				return b.size;
			}
			if (tag->fid->open == M9P_OCLOSED) {
				m9p_rerror(tag, ERR_NOTOPEN);
				return b.size;
			}
			if (OPEN_MODE(tag->fid->open) == M9P_OWRITE) {
				m9p_rerror(tag, ERR_PERM);
				return b.size;
			}
			if (!tag->fid->node->api->read) {
				m9p_rerror(tag, ERR_NOSUP);
			} else {
				tag->fid->node->atime = m9p_now(ctx);
				tag->fid->node->api->read(tag, offset, count);
			}
			return b.size;
		}

		case M9P_TWrite: {
			uint32_t fid, count;
			uint64_t offset;
			uint8_t *data;

			fid = read32(&b);
			offset = read64(&b);
			count = read32(&b);
			data = take(&b, count);
			if (b.error) {
				m9p_rerror(tag, ERR_BADBUF);
				return b.size;
			}
			if (b.offset != b.size) {
				m9p_rerror(tag, ERR_DATALEFT);
				return b.size;
			}

			tag->fid = m9p_get_fid(ctx, fid, 0);
			if (!tag->fid) {
				m9p_rerror(tag, ERR_NOENT);
				return b.size;
			}
			if (!tag->fid->node) {
				m9p_rerror(tag, ERR_BADFID);
				return b.size;
			}
			if (tag->fid->open == M9P_OCLOSED) {
				m9p_rerror(tag, ERR_NOTOPEN);
				return b.size;
			}
			if (OPEN_MODE(tag->fid->open) != M9P_OWRITE && OPEN_MODE(tag->fid->open) != M9P_ORDWR) {
				m9p_rerror(tag, ERR_PERM);
				return b.size;
			}

			if (!tag->fid->node->api->write) {
				m9p_rerror(tag, ERR_NOSUP);
			} else {
				tag->fid->node->mtime = m9p_now(ctx);
				tag->fid->node->api->write(tag, offset, data, count);
			}
			return b.size;
		}

		case M9P_TStat: {
			uint32_t fid;

			fid = read32(&b);
			if (b.error) {
				m9p_rerror(tag, ERR_BADBUF);
				return b.size;
			}
			if (b.offset != b.size) {
				m9p_rerror(tag, ERR_DATALEFT);
				return b.size;
			}

			tag->fid = m9p_get_fid(ctx, fid, 0);
			if (!tag->fid) {
				m9p_rerror(tag, ERR_NOENT);
				return b.size;
			}
			if (!tag->fid->node) {
				m9p_rerror(tag, ERR_BADFID);
				return b.size;
			}

			m9p_rstat(tag);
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
				m9p_rerror(tag, ERR_BADBUF);
				return b.size;
			}
			statlen = read16(&b);
			if (b.error || statlen != b.size - b.offset) {
				m9p_rerror(tag, ERR_BADBUF);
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
				m9p_rerror(tag, ERR_BADBUF);
				return b.size;
			}
			if (b.offset != b.size) {
				m9p_rerror(tag, ERR_DATALEFT);
				return b.size;
			}

			fd = m9p_get_fid(ctx, fid, 0);
			if (!fd || !fd->node) {
				m9p_rerror(tag, ERR_BADFID);
				return b.size;
			}

			/* Metadata changes are not supported. */
			if (changed) {
				m9p_rerror(tag, ERR_NOSUP);
				return b.size;
			}

			/* Virtual files always have a length of zero. */
			if (length != UINT64_MAX) {
				if (length != 0) {
					m9p_rerror(tag, ERR_NOSUP);
					return b.size;
				}

				if (fd->node->type & M9P_QDIR) {
					m9p_rerror(tag, ERR_ISDIR);
					return b.size;
				}

				if (!(fd->node->perm & 02)) {
					m9p_rerror(tag, ERR_PERM);
					return b.size;
				}
			}

			m9p_rwstat(tag);
			return b.size;
		}

		default:
			m9p_rerror(tag, ERR_NOSUP);
			return b.size;
	}
}
