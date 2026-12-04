#pragma once

#include <stddef.h>
#include <stdint.h>

struct m9p_buffer {
	uint8_t *d;
	uint32_t size;
	uint32_t offset;
	int error;
};

static inline uint8_t *take(struct m9p_buffer *b, uint32_t count) {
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
	const uint8_t *p = take(b, 8);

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
	const uint8_t *p = take(b, 4);

	if (!p)
		return 0;

	return ((uint32_t) p[0] << 0) |
	       ((uint32_t) p[1] << 8) |
	       ((uint32_t) p[2] << 16) |
	       ((uint32_t) p[3] << 24);
}

static inline uint16_t read16(struct m9p_buffer *b) {
	const uint8_t *p = take(b, 2);

	if (!p)
		return 0;

	return ((uint16_t) p[0] << 0) |
	       ((uint16_t) p[1] << 8);
}

static inline uint8_t read8(struct m9p_buffer *b) {
	const uint8_t *p = take(b, 1);

	return p ? p[0] : 0;
}

static inline void write64(struct m9p_buffer *b, uint64_t v) {
	uint8_t *p = take(b, 8);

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
	uint8_t *p = take(b, 4);

	if (!p)
		return;

	p[0] = (uint8_t) (v >> 0);
	p[1] = (uint8_t) (v >> 8);
	p[2] = (uint8_t) (v >> 16);
	p[3] = (uint8_t) (v >> 24);
}

static inline void write16(struct m9p_buffer *b, uint16_t v) {
	uint8_t *p = take(b, 2);

	if (!p)
		return;

	p[0] = (uint8_t) (v >> 0);
	p[1] = (uint8_t) (v >> 8);
}

static inline void write8(struct m9p_buffer *b, uint8_t v) {
	uint8_t *p = take(b, 1);

	if (p)
		p[0] = v;
}
