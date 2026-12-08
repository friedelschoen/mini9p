#include "mini9p-buffer.h"
#include "mini9p-defs.h"
#include "mini9p-internal.h"

#include <errno.h>
#include <mini9p-errors.h>
#include <mini9p.h>
#include <stddef.h>
#include <string.h>

uint16_t fill_stat(struct m9p_node *node, struct m9p_stat *stat);
void write_stat(struct m9p_buffer *buf, struct m9p_stat *stat);

void dir_read(struct m9p_tag *tag, uint64_t offset, uint32_t count) {
	static uint8_t buffer[1024];

	struct m9p_node *node = tag->fid->node, *child;
	uint16_t statsz;
	struct m9p_stat stat;
	struct m9p_buffer b = { 0 };
	b.d = buffer;
	b.size = MIN(count, sizeof(buffer));

	for (child = node->child; child != NULL; child = child->sibling) {
		statsz = fill_stat(child, &stat);
		if (offset > 0) {
			if (offset < statsz) {
				/* partial read */
				m9p_rerror(tag, ERR_IO);
				return;
			}
			offset -= statsz;
			continue;
		}
		if (statsz > b.size - b.offset)
			break;

		write_stat(&b, &stat);
	}
	if (offset) {
		m9p_rerror(tag, ERR_IO);
		return;
	}
	if (b.error) {
		m9p_rerror(tag, ERR_BADRBUF);
		return;
	}
	m9p_rread(tag, b.d, b.offset);
}

static const struct m9p_node_api dir_api = {
	0, /* open */
	0, /* clunk */
	dir_read,
	0, /* write */
	0, /* flush */
	0  /* stat */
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

static int make_node(struct m9p *ctx, struct m9p_node *dir, const char *name, uint32_t perm, unsigned char qid_type, const struct m9p_node_api *api, struct m9p_node *dest) {
	int ret;

	if (!api || !dest)
		return -EINVAL;
	if (dir) {
		if (!name)
			return -EINVAL;
		if (!(dir->type & M9P_QDIR))
			return -ENOTDIR;
		if (!*name || strchr(name, '/') ||
		    strcmp(name, ".") == 0 ||
		    strcmp(name, "..") == 0)
			return -EINVAL;
		ctx = dir->ctx;
	} else {
		if (ctx->root)
			return -EEXIST;
		name = "/";
	}

	if (strlen(name) >= sizeof(dest->name))
		return -ENAMETOOLONG;

	memset(dest, 0, sizeof(*dest));

	dest->ctx = ctx;
	dest->parent = dir;
	dest->perm = perm;
	dest->type = qid_type;
	dest->atime = dest->mtime = m9p_now(ctx);
	dest->api = api;

	strlcpy(dest->name, name, sizeof(dest->name));

	dest->path = ctx->path_head;

	ret = insert_sibling(
	    dir ? &dir->child : &ctx->root,
	    dest);

	if (ret == 0)
		ctx->path_head++;

	return ret;
}

int m9p_mkdir(struct m9p_node *dir, const char *name, uint32_t perm, struct m9p_node *dest) {
	return make_node(NULL, dir, name, perm, M9P_QDIR, &dir_api, dest);
}

int m9p_mkfile(struct m9p_node *dir, const char *name, uint32_t perm, const struct m9p_node_api *api, struct m9p_node *dest) {
	return make_node(NULL, dir, name, perm, M9P_QFILE, api, dest);
}

int m9p_mkrootdir(struct m9p *ctx, uint32_t perm, struct m9p_node *dest) {
	return make_node(ctx, NULL, NULL, perm, M9P_QDIR, &dir_api, dest);
}

int m9p_mkrootfile(struct m9p *ctx, uint32_t perm, const struct m9p_node_api *api, struct m9p_node *dest) {
	return make_node(ctx, NULL, NULL, perm, M9P_QFILE, api, dest);
}

int m9p_unlink(struct m9p_node *node, int force) {
	struct m9p_node **p;

	if (!node || !node->ctx)
		return -EINVAL;

	if (!force && node->refcnt)
		return -EBUSY;
	if (!force && node->child)
		return -ENOTEMPTY;

	p = node->parent
	      ? &node->parent->child
	      : &node->ctx->root;

	while (*p && *p != node)
		p = &(*p)->sibling;

	if (!*p)
		return -ENOENT;

	*p = node->sibling;

	if (node->parent)
		m9p_modified(node->parent);

	node->parent = NULL;
	node->sibling = NULL;

	return 0;
}

void m9p_modified(struct m9p_node *node) {
	if (node->version_incr) {
		node->version++;
		node->version_incr = 0;
	}
	node->mtime = m9p_now(node->ctx);
}
