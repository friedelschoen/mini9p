#pragma once

#include <mini9p.h>

static inline uint32_t m9p_now(struct m9p *ctx) {
	return ctx->time ? ctx->time(ctx->userdata) : 0;
}

struct m9p_tag *m9p_get_tag(struct m9p *ctx, uint16_t num, int create);
struct m9p_fid *m9p_get_fid(struct m9p *ctx, uint32_t num, int create);
void m9p_free_tag(struct m9p_tag *tag);
void m9p_unref_fid(struct m9p_fid *fid);
struct m9p_fid *m9p_alloc_fid(struct m9p *ctx, uint32_t num);
void m9p_set_fid_node(struct m9p_fid *fid, struct m9p_node *node);
void m9p_set_tag_fid(struct m9p_tag *tag, struct m9p_fid *fid);
void m9p_clunk_fid(struct m9p_fid *fid);
void m9p_send_error(struct m9p *ctx, uint16_t tagnum, const char *message);

void m9p_rversion(struct m9p_tag *tag, uint32_t msize, const char *version);
void m9p_rwstat(struct m9p_tag *tag);
void m9p_rattach(struct m9p_tag *tag);
void m9p_rwalk(struct m9p_tag *tag, uint16_t nrqid, struct m9p_node **rqid);
void m9p_rstat(struct m9p_tag *tag);
