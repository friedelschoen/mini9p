#include "mini9p-defs.h"
#include "mini9p-internal.h"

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
	}                                                                           \
                                                                                \
	void m9p_free_##sys(struct m9p_##sys *o) {                                  \
		o->ctx = NULL;                                                          \
	}

LIST_FUNCTIONS(tag, uint16_t)
LIST_FUNCTIONS(fid, uint32_t)
