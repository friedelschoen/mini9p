/* 9P2000 wire-level regression tests using Check. */
#include "mini9p.h"

#include <check.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CAP 512

static struct m9p ctx;
static struct m9p_node root, dev, hello, ctl;
static uint8_t tx[CAP], req[CAP], resp[CAP], content[64];
static uint32_t pos, received, calls, content_len;
static uint16_t tag;
static unsigned userdata_cookie;

/* Independent wire codec, deliberately not using mini9p-encode.h. */
static uint64_t get(const uint8_t *p, unsigned n) {
	uint64_t v = 0;
	for (unsigned i = 0; i < n; i++) v |= (uint64_t) p[i] << (8 * i);
	return v;
}
static void put(uint64_t v, unsigned n) {
	if (pos > CAP || n > CAP - pos) abort();
	for (unsigned i = 0; i < n; i++) req[pos++] = (uint8_t) (v >> (8 * i));
}
static void bytes(const void *p, uint32_t n) {
	if (pos > CAP || n > CAP - pos) abort();
	memcpy(req + pos, p, n);
	pos += n;
}
static void str(const char *s) {
	put(strlen(s), 2);
	bytes(s, (uint32_t) strlen(s));
}
static void begin(uint8_t type) {
	pos = 0;
	put(0, 4);
	put(type, 1);
	put(type == 100 ? (tag = 65535) : ++tag, 2);
}
static void frame(void) {
	for (unsigned i = 0; i < 4; i++) req[i] = (uint8_t) (pos >> (8 * i));
}
static void capture(uint8_t *p, uint32_t n, void *aux) {
	ck_assert_ptr_eq(aux, &userdata_cookie);
	calls++;
	if (n > CAP) {
		received = 0;
		return;
	}
	memcpy(resp, p, n);
	received = n;
}
static int send(void) {
	frame();
	received = calls = 0;
	return m9p_feed(&ctx, req, pos) == pos && calls == 1 && received >= 7 &&
	       get(resp, 4) == received && get(resp + 5, 2) == tag;
}
static int reply(unsigned type) {
	ck_assert_msg(send(), "invalid response framing or consumption");

	if (resp[4] != type && resp[4] == 107 && received >= 9 &&
	    get(resp + 7, 2) <= received - 9)
		ck_abort_msg("expected response type %u, got Rerror: %.*s",
		             type, (int) get(resp + 7, 2), (const char *) resp + 9);

	ck_assert_uint_eq(resp[4], type);
	return 1;
}
static int error(const char *s) {
	return reply(107) && received == 9 + strlen(s) && get(resp + 7, 2) == strlen(s) && !memcmp(resp + 9, s, strlen(s));
}
static void read_file(struct m9p_tag *request, uint64_t off, uint32_t count) {
	if (off >= content_len) {
		m9p_rread(request, content, 0);
		return;
	}
	uint32_t left = content_len - (uint32_t) off;
	uint32_t n = count < left ? count : left;
	m9p_rread(request, content + (size_t) off, n);
}
static void write_file(struct m9p_tag *request, uint64_t off, uint8_t *in, uint32_t count) {
	if (off > content_len || off > sizeof(content)) {
		m9p_rerror(request, "invalid offset");
		return;
	}
	uint32_t left = (uint32_t) sizeof(content) - (uint32_t) off;
	uint32_t n = count < left ? count : left;
	memcpy(content + (size_t) off, in, n);
	if (off + n > content_len) content_len = (uint32_t) off + n;
	m9p_modified(request->fid->node);
	m9p_rwrite(request, n);
}
static uint32_t clock_cb(void *aux) {
	ck_assert_ptr_eq(aux, &userdata_cookie);
	return 123456;
}
static const struct m9p_node_api ro = { .read = read_file };
static const struct m9p_node_api rw = { .read = read_file, .write = write_file };
static void setup(void) {
	tag = 0;
	pos = received = calls = 0;
	memset(tx, 0, sizeof(tx));
	memset(content, 0, sizeof(content));
	memcpy(content, "hello world\n", 12);
	content_len = 12;
	ck_assert(m9p_init(&ctx, capture, clock_cb, &userdata_cookie, tx, sizeof(tx)) == 0);
	ck_assert(m9p_mkdir(&ctx, NULL, "root", 0555, &root) == 0);
	ck_assert(m9p_mkdir(&ctx, &root, "dev", 0555, &dev) == 0);
	ck_assert(m9p_mkfile(&ctx, &dev, "hello", 0444, &ro, &hello) == 0);
	ck_assert(m9p_mkfile(&ctx, &dev, "ctl", 0666, &rw, &ctl) == 0);
}
static int attach(uint32_t fid) {
	begin(104);
	put(fid, 4);
	put(UINT32_MAX, 4);
	str("none");
	str("");
	return reply(105) && received == 20 && get(resp + 12, 8) == root.path;
}
static void walk(uint32_t fid, uint32_t newfid, unsigned n, const char *a, const char *b) {
	begin(110);
	put(fid, 4);
	put(newfid, 4);
	put(n, 2);
	if (n > 0) str(a);
	if (n > 1) str(b);
}
static int open_f(uint32_t fid, unsigned mode) {
	begin(112);
	put(fid, 4);
	put(mode, 1);
	return reply(113) && received == 24;
}
static void read_f(uint32_t fid, uint64_t off, uint32_t n) {
	begin(116);
	put(fid, 4);
	put(off, 8);
	put(n, 4);
}
static void clunk(uint32_t fid) {
	begin(120);
	put(fid, 4);
}
static void file_f(uint32_t fid, const char *name) {
	ck_assert(attach(20));
	walk(20, fid, 2, "dev", name);
	ck_assert(reply(111) && get(resp + 7, 2) == 2);
}
START_TEST(test_sorted_insertion) {
	struct m9p_node dup;
	ck_assert(dev.child == &ctl && ctl.sibling == &hello && !hello.sibling);
	ck_assert(m9p_mkfile(&ctx, &dev, "ctl", 0444, &ro, &dup) == -EEXIST);
}
END_TEST

START_TEST(test_version) {
	begin(100);
	put(256, 4);
	str("9P2000");
	ck_assert(reply(101));
	ck_assert(received == 19 && get(resp + 7, 4) == 256 && get(resp + 11, 2) == 6 && !memcmp(resp + 13, "9P2000", 6));
}
END_TEST

START_TEST(test_attach_duplicate) {
	ck_assert(attach(20));
	begin(104);
	put(20, 4);
	put(UINT32_MAX, 4);
	str("none");
	str("");
	ck_assert(error("fid already in use"));
}
END_TEST

START_TEST(test_walk_clone) {
	file_f(5, "hello");
	walk(5, 6, 0, NULL, NULL);
	ck_assert(reply(111) && received == 9 && get(resp + 7, 2) == 0);
	ck_assert(open_f(6, 0));
	read_f(6, 0, 5);
	ck_assert(reply(117) && get(resp + 7, 4) == 5);
	ck_assert_mem_eq(resp + 11, "hello", 5);
}
END_TEST

START_TEST(test_partial_walk) {
	ck_assert(attach(20));
	walk(20, 20, 2, "dev", "missing");
	ck_assert(reply(111) && get(resp + 7, 2) == 1);
	walk(20, 5, 2, "dev", "missing");
	ck_assert(reply(111) && get(resp + 7, 2) == 1);
	walk(20, 5, 1, "missing", NULL);
	ck_assert(error("file does not exist"));
	/* Both failed walks must leave newfid available and fid 20 at root. */
	walk(20, 5, 2, "dev", "hello");
	ck_assert(reply(111) && get(resp + 7, 2) == 2);
}
END_TEST

START_TEST(test_read_partial_eof) {
	file_f(5, "hello");
	ck_assert(open_f(5, 0));
	read_f(5, 6, 100);
	ck_assert(reply(117) && received == 17 && get(resp + 7, 4) == 6 && !memcmp(resp + 11, "world\n", 6));
	read_f(5, 12, 100);
	ck_assert(reply(117) && received == 11 && get(resp + 7, 4) == 0);
}
END_TEST

START_TEST(test_write_readback) {
	file_f(5, "ctl");
	ck_assert(open_f(5, 2));
	begin(118);
	put(5, 4);
	put(0, 8);
	put(3, 4);
	bytes("ABC", 3);
	ck_assert(reply(119) && received == 11 && get(resp + 7, 4) == 3);
	read_f(5, 0, 3);
	ck_assert(reply(117));
	ck_assert_uint_eq(received, 14);
	ck_assert_mem_eq(resp + 11, "ABC", 3);
}
END_TEST

START_TEST(test_open_rdwr_readonly) {
	file_f(5, "hello");
	begin(112);
	put(5, 4);
	put(2, 1);
	ck_assert(error("permission denied"));
}
END_TEST

START_TEST(test_read_unopened) {
	file_f(5, "hello");
	read_f(5, 0, 3);
	ck_assert(reply(107));
}
END_TEST

START_TEST(test_clunk) {
	file_f(5, "hello");
	clunk(5);
	ck_assert(reply(121) && received == 7);
	read_f(5, 0, 1);
	ck_assert(reply(107));
}
END_TEST

/* Validate every stat record's length, type, mode and four strings. */
static void stat_ok(const uint8_t *p, uint32_t n, const char *name, int dir) {
	uint32_t off = 41;
	ck_assert(n >= 49);
	ck_assert_uint_eq(get(p, 2) + 2, n);
	ck_assert_uint_eq(get(p + 2, 2), 0);
	ck_assert_uint_eq(get(p + 4, 4), 0);
	ck_assert_uint_eq(p[8], dir ? 0x80 : 0);
	ck_assert_int_eq(!!(get(p + 21, 4) & UINT32_C(0x80000000)), dir);

	for (unsigned i = 0; i < 4; i++) {
		const char *s = i ? "none" : name;
		uint32_t len;

		ck_assert(n - off >= 2);
		len = (uint32_t) get(p + off, 2);
		off += 2;
		ck_assert(len <= n - off);
		ck_assert_uint_eq(len, strlen(s));
		ck_assert_mem_eq(p + off, s, len);
		off += len;
	}
	ck_assert_uint_eq(off, n);
}
START_TEST(test_stat_layout) {
	ck_assert(attach(20));
	begin(124);
	put(20, 4);
	ck_assert(reply(125) && received >= 9);
	ck_assert_uint_eq(get(resp + 7, 2), received - 9);
	stat_ok(resp + 9, received - 9, "root", 1);
	ck_assert_uint_eq(get(resp + 9 + 25, 4), 123456);
	ck_assert_uint_eq(get(resp + 9 + 29, 4), 123456);
}
END_TEST

START_TEST(test_directory_reads) {
	ck_assert(attach(20));
	walk(20, 5, 1, "dev", NULL);
	ck_assert(reply(111));
	ck_assert(open_f(5, 0));
	read_f(5, 0, 70);
	ck_assert(reply(117) && received == 75 && get(resp + 7, 4) == 64);
	stat_ok(resp + 11, 64, "ctl", 0);
	read_f(5, 64, 70);
	ck_assert(reply(117) && received == 77 && get(resp + 7, 4) == 66);
	stat_ok(resp + 11, 66, "hello", 0);
	read_f(5, 130, 70);
	ck_assert(reply(117) && received == 11);
}
END_TEST

START_TEST(test_incomplete_frames) {
	begin(104);
	put(20, 4);
	put(UINT32_MAX, 4);
	str("none");
	str("");
	frame();
	for (uint32_t n = 0; n < pos; n++) {
		calls = 0;
		ck_assert_msg(m9p_feed(&ctx, req, n) == 0 && calls == 0,
		              "unexpected response for prefix length %u", (unsigned) n);
	}

	ck_assert(reply(105));
}
END_TEST

START_TEST(test_malformed_walk) {
	ck_assert(attach(20));
	walk(20, 5, 1, "dev", NULL);
	pos--;
	ck_assert(reply(107));
}
END_TEST


static Suite *mini9p_suite(void) {
	Suite *suite;
	TCase *tc;

	suite = suite_create("mini9p");

	tc = tcase_create("VFS");
	tcase_add_checked_fixture(tc, setup, NULL);
	tcase_add_test(tc, test_sorted_insertion);
	suite_add_tcase(suite, tc);

	tc = tcase_create("session");
	tcase_add_checked_fixture(tc, setup, NULL);
	tcase_add_test(tc, test_version);
	tcase_add_test(tc, test_attach_duplicate);
	tcase_add_test(tc, test_clunk);
	suite_add_tcase(suite, tc);

	tc = tcase_create("walk");
	tcase_add_checked_fixture(tc, setup, NULL);
	tcase_add_test(tc, test_walk_clone);
	tcase_add_test(tc, test_partial_walk);
	suite_add_tcase(suite, tc);

	tc = tcase_create("I/O");
	tcase_add_checked_fixture(tc, setup, NULL);
	tcase_add_test(tc, test_read_partial_eof);
	tcase_add_test(tc, test_write_readback);
	tcase_add_test(tc, test_open_rdwr_readonly);
	tcase_add_test(tc, test_read_unopened);
	suite_add_tcase(suite, tc);

	tc = tcase_create("stat");
	tcase_add_checked_fixture(tc, setup, NULL);
	tcase_add_test(tc, test_stat_layout);
	tcase_add_test(tc, test_directory_reads);
	suite_add_tcase(suite, tc);

	tc = tcase_create("framing");
	tcase_add_checked_fixture(tc, setup, NULL);
	tcase_add_test(tc, test_incomplete_frames);
	tcase_add_test(tc, test_malformed_walk);
	suite_add_tcase(suite, tc);

	return suite;
}

int main(void) {
	Suite *suite;
	SRunner *runner;
	int failed;

	suite = mini9p_suite();
	runner = srunner_create(suite);

	srunner_run_all(runner, CK_VERBOSE);
	failed = srunner_ntests_failed(runner);

	srunner_free(runner);

	return failed == 0 ? 0 : 1;
}
