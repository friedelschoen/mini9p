/* Deferred-response regression tests using Check. Independent wire codec. */
#include "mini9p.h"

#include <check.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define CAP   512
#define LIMIT 1024

static struct m9p ctx;
static struct m9p_node root, stream;
static uint8_t tx[CAP], req[CAP], resp[CAP];
static uint32_t pos, calls, received;
static unsigned cookie, nreads, nwrites, nflushes;
static struct m9p_tag *reads[LIMIT], *write_tag, *flushed_tag;
static struct m9p_fid *read_fid;
static uint8_t write_data[CAP];
static uint32_t write_count;

static uint64_t get(const uint8_t *p, unsigned n) {
	uint64_t v = 0;
	for (unsigned i = 0; i < n; i++) v |= (uint64_t) p[i] << (8 * i);
	return v;
}
static void put(uint64_t v, unsigned n) {
	ck_assert(n <= CAP - pos);
	for (unsigned i = 0; i < n; i++) req[pos++] = (uint8_t) (v >> (8 * i));
}
static void bytes(const void *p, uint32_t n) {
	ck_assert(n <= CAP - pos);
	memcpy(req + pos, p, n);
	pos += n;
}
static void str(const char *s) {
	put(strlen(s), 2);
	bytes(s, (uint32_t) strlen(s));
}
static void begin(unsigned type, uint16_t tag) {
	pos = 0;
	put(0, 4);
	put(type, 1);
	put(tag, 2);
}
static void capture(uint8_t *p, uint32_t n, void *aux) {
	ck_assert_ptr_eq(aux, &cookie);
	ck_assert(n >= 7 && n <= CAP);
	ck_assert_uint_eq(get(p, 4), n);
	calls++;
	memcpy(resp, p, n);
	received = n;
}
static void clear_capture(void) {
	calls = received = 0;
}
static void feed(void) {
	for (unsigned i = 0; i < 4; i++) req[i] = (uint8_t) (pos >> (8 * i));
	clear_capture();
	ck_assert_uint_eq(m9p_feed(&ctx, req, pos), pos);
}
static void expect(unsigned type, uint16_t tag) {
	ck_assert_uint_eq(calls, 1);
	ck_assert(received >= 7);
	ck_assert_uint_eq(resp[4], type);
	ck_assert_uint_eq(get(resp + 5, 2), tag);
}
static void expect_read(uint16_t tag, const char *data) {
	size_t n = strlen(data);
	expect(117, tag);
	ck_assert_uint_eq(received, 11 + n);
	ck_assert_uint_eq(get(resp + 7, 4), n);
	ck_assert_mem_eq(resp + 11, data, n);
}
static void read_cb(struct m9p_tag *tag, uint64_t offset, uint32_t count) {
	(void) offset;
	(void) count;
	ck_assert(nreads < LIMIT);
	reads[nreads++] = tag;
	read_fid = tag->fid;
	/* Returning without a response defers completion. */
}
static void write_cb(struct m9p_tag *tag, uint64_t offset, uint8_t *data, uint32_t count) {
	(void) offset;
	ck_assert(count <= sizeof(write_data));
	memcpy(write_data, data, count); /* The feed buffer is borrowed. */
	write_count = count;
	write_tag = tag;
	nwrites++;
}
static void flush_cb(struct m9p_tag *tag) {
	nflushes++;
	flushed_tag = tag;
	/* Simulate hardware that cannot be cancelled immediately. */
}
static const struct m9p_node_api api = {
	.read = read_cb,
	.write = write_cb,
	.flush = flush_cb,
};
static void attach(uint32_t fid, uint16_t tag) {
	begin(104, tag);
	put(fid, 4);
	put(UINT32_MAX, 4);
	str("none");
	str("");
	feed();
}
static void clunk(uint32_t fid, uint16_t tag) {
	begin(120, tag);
	put(fid, 4);
	feed();
}
static void read_f(uint32_t fid, uint16_t tag) {
	begin(116, tag);
	put(fid, 4);
	put(0, 8);
	put(32, 4);
	feed();
}
static void flush(uint16_t tag, uint16_t oldtag) {
	begin(108, tag);
	put(oldtag, 2);
	feed();
}
static void setup(void) {
	nreads = nwrites = nflushes = 0;
	write_tag = flushed_tag = NULL;
	read_fid = NULL;
	memset(reads, 0, sizeof(reads));
	memset(tx, 0, sizeof(tx));
	ck_assert_int_eq(m9p_init(&ctx, capture, NULL, &cookie, tx, sizeof(tx)), 0);
	ck_assert_int_eq(m9p_mkdir(&ctx, NULL, "root", 0555, &root), 0);
	ck_assert_int_eq(m9p_mkfile(&ctx, &root, "stream", 0666, &api, &stream), 0);
	begin(100, UINT16_MAX);
	put(CAP, 4);
	str("9P2000");
	feed();
	expect(101, UINT16_MAX);
	attach(1, 1);
	expect(105, 1);
	begin(110, 2);
	put(1, 4);
	put(2, 4);
	put(1, 2);
	str("stream");
	feed();
	expect(111, 2);
	begin(112, 3);
	put(2, 4);
	put(2, 1);
	feed();
	expect(113, 3);
}

START_TEST(test_deferred_read) {
	read_f(2, 10);
	ck_assert_uint_eq(calls, 0);
	ck_assert_uint_eq(nreads, 1);
	m9p_rread(reads[0], (const uint8_t *) "abc", 3);
	expect_read(10, "abc");
	/* A completed tag can be used again. */
	read_f(2, 10);
	ck_assert_uint_eq(calls, 0);
	ck_assert_uint_eq(nreads, 2);
	m9p_rread(reads[1], (const uint8_t *) "def", 3);
	expect_read(10, "def");
}
END_TEST

START_TEST(test_deferred_error) {
	read_f(2, 10);
	ck_assert_uint_eq(calls, 0);
	m9p_rerror(reads[0], "device error");
	expect(107, 10);
	ck_assert_uint_eq(received, 21);
	ck_assert_uint_eq(get(resp + 7, 2), 12);
	ck_assert_mem_eq(resp + 9, "device error", 12);
}
END_TEST

START_TEST(test_out_of_order) {
	read_f(2, 10);
	ck_assert_uint_eq(calls, 0);
	read_f(2, 11);
	ck_assert_uint_eq(calls, 0);
	ck_assert_uint_eq(nreads, 2);
	ck_assert_ptr_ne(reads[0], reads[1]);
	m9p_rread(reads[1], (const uint8_t *) "second", 6);
	expect_read(11, "second");
	clear_capture();
	m9p_rread(reads[0], (const uint8_t *) "first", 5);
	expect_read(10, "first");
}
END_TEST

START_TEST(test_deferred_write) {
	begin(118, 10);
	put(2, 4);
	put(0, 8);
	put(3, 4);
	bytes("abc", 3);
	feed();
	ck_assert_uint_eq(calls, 0);
	ck_assert_uint_eq(nwrites, 1);
	/* Overwrite the request buffer with another transaction. */
	read_f(2, 11);
	ck_assert_uint_eq(calls, 0);
	ck_assert_uint_eq(write_count, 3);
	ck_assert_mem_eq(write_data, "abc", 3);
	m9p_rwrite(write_tag, 2); /* A short write is legal. */
	expect(119, 10);
	ck_assert_uint_eq(received, 11);
	ck_assert_uint_eq(get(resp + 7, 4), 2);
	clear_capture();
	m9p_rread(reads[0], (const uint8_t *) "ok", 2);
	expect_read(11, "ok");
}
END_TEST

START_TEST(test_flush_unknown) {
	flush(10, 1234);
	expect(109, 10);
	ck_assert_uint_eq(received, 7);
	ck_assert_uint_eq(nflushes, 0);
}
END_TEST

START_TEST(test_duplicate_active_tag) {
	read_f(2, 10);
	ck_assert_uint_eq(calls, 0);
	read_f(2, 10);
	/* Duplicate active tags violate 9P. Never dispatch twice. */
	ck_assert_uint_eq(nreads, 1);
	clear_capture();
	m9p_rread(reads[0], (const uint8_t *) "ok", 2);
	expect_read(10, "ok");
}
END_TEST

START_TEST(test_fid_slot_reuse_and_stability) {
	read_f(2, 10);
	ck_assert_uint_eq(calls, 0);
	struct m9p_fid *saved = read_fid;
	for (unsigned i = 0; i < LIMIT; i++) {
		attach(100 + i, 20);
		expect(105, 20);
		clunk(100 + i, 21);
		expect(121, 21);
	}
	/* An unrelated fid allocation/free may not move the live fid. */
	ck_assert_ptr_eq(saved->node, &stream);
	read_f(2, 11);
	ck_assert_uint_eq(calls, 0);
	ck_assert_ptr_eq(read_fid, saved);
	m9p_rread(reads[0], (const uint8_t *) "a", 1);
	expect_read(10, "a");
	clear_capture();
	m9p_rread(reads[1], (const uint8_t *) "b", 1);
	expect_read(11, "b");
}
END_TEST

START_TEST(test_fid_capacity) {
	unsigned i;
	for (i = 0; i < LIMIT; i++) {
		attach(100 + i, 20);
		ck_assert_uint_eq(calls, 1);
		if (resp[4] == 107) {
			expect(107, 20);
			break;
		}
		expect(105, 20);
	}
	ck_assert_msg(i > 0 && i < LIMIT, "expected finite fid pool below test limit");
	clunk(100, 21);
	expect(121, 21);
	attach(100 + i, 20);
	expect(105, 20);
	clunk(100, 21); /* Previously released fid must remain absent. */
	expect(107, 21);
}
END_TEST

START_TEST(test_tag_capacity_and_reuse) {
	unsigned i;
	for (i = 0; i < LIMIT; i++) {
		read_f(2, (uint16_t) (100 + i));
		if (calls != 0) {
			expect(107, (uint16_t) (100 + i));
			break;
		}
		ck_assert_uint_eq(nreads, i + 1);
	}
	ck_assert_msg(i > 0 && i < LIMIT, "expected finite tag pool below test limit");
	ck_assert_uint_eq(nreads, i);
	clear_capture();
	m9p_rread(reads[0], (const uint8_t *) "a", 1);
	expect_read(100, "a");
	read_f(2, (uint16_t) (100 + i));
	ck_assert_uint_eq(calls, 0);
	ck_assert_uint_eq(nreads, i + 1);
	for (unsigned j = 1; j <= i; j++) {
		clear_capture();
		m9p_rread(reads[j], (const uint8_t *) "b", 1);
		expect_read((uint16_t) (100 + j), "b");
	}
}
END_TEST

int main(void) {
	Suite *suite = suite_create("mini9p deferred");
	TCase *tc = tcase_create("async and allocation");
	tcase_add_checked_fixture(tc, setup, NULL);
	tcase_add_test(tc, test_deferred_read);
	tcase_add_test(tc, test_deferred_error);
	tcase_add_test(tc, test_out_of_order);
	tcase_add_test(tc, test_deferred_write);
	tcase_add_test(tc, test_flush_unknown);
	tcase_add_test(tc, test_duplicate_active_tag);
	tcase_add_test(tc, test_fid_slot_reuse_and_stability);
	tcase_add_test(tc, test_fid_capacity);
	tcase_add_test(tc, test_tag_capacity_and_reuse);
	suite_add_tcase(suite, tc);
	SRunner *runner = srunner_create(suite);
	srunner_run_all(runner, CK_VERBOSE);
	int failed = srunner_ntests_failed(runner);
	srunner_free(runner);
	return failed ? 1 : 0;
}
