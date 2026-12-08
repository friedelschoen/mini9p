#include "mini9p-defs.h"
#include "mini9p-internal.h"
#include "mini9p.h"

#include <string.h>

#define LIST_FUNCTIONS(sys, systype)                                            \
	struct m9p_##sys *m9p_get_##sys(struct m9p *ctx, systype num, int create) { \
		struct m9p_##sys *o, *slot = NULL;                                      \
                                                                                \
		for (size_t i = 0; i < (size_t) ARRAY_SIZE(ctx->sys##s); i++) {         \
			o = &ctx->sys##s[i];                                                \
                                                                                \
			if (o->ctx) {                                                       \
				if (o->sys == num)                                              \
					return o;                                                   \
			} else if (!slot) {                                                 \
				slot = o;                                                       \
			}                                                                   \
		}                                                                       \
                                                                                \
		if (!create || !slot)                                                   \
			return NULL;                                                        \
                                                                                \
		memset(slot, 0, sizeof(*slot));                                         \
		slot->ctx = ctx;                                                        \
		slot->sys = num;                                                        \
		return slot;                                                            \
	}

LIST_FUNCTIONS(tag, uint16_t)
/* A clunked fid remains allocated until its last request completes. */
struct m9p_fid *m9p_get_fid(struct m9p *ctx, uint32_t num, int create) {
	struct m9p_fid *slot = NULL;

	for (size_t i = 0; i < ARRAY_SIZE(ctx->fids); i++) {
		struct m9p_fid *fid = &ctx->fids[i];

		if (fid->ctx) {
			if (fid->open != M9P_OCLUNKED && fid->fid == num)
				return create ? NULL : fid;
		} else if (!slot) {
			slot = fid;
		}
	}

	if (!create || !slot)
		return NULL;

	memset(slot, 0, sizeof(*slot));
	slot->ctx = ctx;
	slot->fid = num;
	slot->open = M9P_OCLOSED;
	slot->refcnt = 1; /* Client reference. */
	return slot;
}

struct m9p_fid *m9p_alloc_fid(struct m9p *ctx, uint32_t num) {
	return m9p_get_fid(ctx, num, 1);
}

void m9p_set_fid_node(struct m9p_fid *fid, struct m9p_node *node) {
	if (fid->node == node)
		return;

	if (node)
		node->refcnt++;
	if (fid->node)
		fid->node->refcnt--;
	fid->node = node;
}

void m9p_unref_fid(struct m9p_fid *fid) {
	if (--fid->refcnt != 0)
		return;

	m9p_set_fid_node(fid, NULL);
	fid->ctx = NULL;
}

void m9p_set_tag_fid(struct m9p_tag *tag, struct m9p_fid *fid) {
	if (tag->fid == fid)
		return;

	if (fid)
		fid->refcnt++;
	if (tag->fid)
		m9p_unref_fid(tag->fid);
	tag->fid = fid;
}

void m9p_clunk_fid(struct m9p_fid *fid) {
	if (fid->open == M9P_OCLUNKED)
		return;

	fid->open = M9P_OCLUNKED;
	m9p_unref_fid(fid);
}

void m9p_free_tag(struct m9p_tag *tag) {
	m9p_set_tag_fid(tag, NULL);
	tag->flush_target = NULL;
	tag->ctx = NULL;
}
