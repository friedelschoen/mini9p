#include "mini9p-defs.h"
#include "mini9p-internal.h"

#include <errno.h>
#include <mini9p.h>
#include <string.h>

int m9p_init(struct m9p *ctx, m9p_send_t send, m9p_time_t time, void *userdata, unsigned char *buf, uint32_t buf_size) {
	if (!ctx || !buf)
		return -EINVAL;
	if (buf_size < MIN_MSG_SIZE)
		return -ENOSPC;

	memset(ctx, 0, sizeof(*ctx));
	ctx->send = send;
	ctx->time = time;
	ctx->userdata = userdata;
	ctx->buf = buf;
	ctx->msize = ctx->buf_size = buf_size;
	return 0;
}
