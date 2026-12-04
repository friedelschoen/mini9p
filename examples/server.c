#define _POSIX_C_SOURCE 200809L
#include "mini9p.h"

#include <arpa/inet.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define MSIZE 8192

struct demo {
	struct m9p ctx;
	struct m9p_node root, dev, hello, led, counter, clock;
	uint8_t response[MSIZE];
	int socket;
	int led_on;
	unsigned long counter_value;
	int failed;
};

static void demo_open(struct m9p_tag *tag, uint8_t mode) {
	(void) mode;
	tag->fid->userdata = tag->ctx->userdata;
	m9p_ropen(tag, 0);
}

static void read_text(struct m9p_tag *tag, const char *text,
                      uint64_t offset, uint32_t count) {
	size_t len = strlen(text);
	if (offset >= len) {
		m9p_rread(tag, (const uint8_t *) "", 0);
		return;
	}
	len -= (size_t) offset;
	if (len > count)
		len = count;
	m9p_rread(tag, (const uint8_t *) text + (size_t) offset,
	          (uint32_t) len);
}

static void demo_read(struct m9p_tag *tag, uint64_t offset,
                      uint32_t count) {
	struct m9p_fid *fd = tag->fid;
	struct demo *d = fd->userdata;
	char text[64];

	if (fd->node == &d->hello) {
		read_text(tag, "Hello from mini9p!\n", offset, count);
		return;
	}
	if (fd->node == &d->led) {
		read_text(tag, d->led_on ? "on\n" : "off\n", offset, count);
		return;
	}
	if (fd->node == &d->counter)
		snprintf(text, sizeof(text), "%lu\n", d->counter_value);
	else if (fd->node == &d->clock) {
		time_t now = time(NULL);
		struct tm tm;
		if (!gmtime_r(&now, &tm) ||
		    !strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%SZ\n", &tm)) {
			m9p_rerror(tag, "clock unavailable");
			return;
		}
	} else {
		m9p_rerror(tag, "unknown device");
		return;
	}

	read_text(tag, text, offset, count);
}

static int command(const uint8_t *data, uint32_t count, const char *word) {
	size_t len = strlen(word);
	if (count && data[count - 1] == '\n')
		count--;
	return count == len && memcmp(data, word, len) == 0;
}

static void demo_write(struct m9p_tag *tag, uint64_t offset, uint8_t *data, uint32_t count) {
	struct m9p_fid *fd = tag->fid;
	struct demo *d = fd->userdata;

	if (offset != 0) {
		m9p_rerror(tag, "invalid command offset");
		return;
	}
	if (fd->node == &d->led) {
		if (command(data, count, "on"))
			d->led_on = 1;
		else if (command(data, count, "off"))
			d->led_on = 0;
		else if (command(data, count, "toggle"))
			d->led_on = !d->led_on;
		else {
			m9p_rerror(tag, "expected on, off or toggle");
			return;
		}
		printf("LED: %s\n", d->led_on ? "on" : "off");
	} else if (fd->node == &d->counter) {
		if (command(data, count, "inc"))
			d->counter_value++;
		else if (command(data, count, "reset"))
			d->counter_value = 0;
		else {
			m9p_rerror(tag, "expected inc or reset");
			return;
		}
		printf("Counter: %lu\n", d->counter_value);
	} else {
		m9p_rerror(tag, "read-only device");
		return;
	}
	m9p_modified(fd->node);
	m9p_rwrite(tag, count);
}

static const struct m9p_node_api read_api = {
	.open = demo_open,
	.read = demo_read
};
static const struct m9p_node_api rw_api = {
	.open = demo_open,
	.read = demo_read,
	.write = demo_write
};

static uint32_t demo_time(void *userdata) {
	(void) userdata;
	return (uint32_t) time(NULL);
}

static void send_response(uint8_t *data, uint32_t count, void *userdata) {
	struct demo *d = userdata;
	uint32_t sent = 0;
	if (d->failed)
		return;
	while (sent < count) {
		ssize_t n = send(d->socket, data + sent, count - sent, 0);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0) {
			d->failed = 1;
			return;
		}
		sent += (uint32_t) n;
	}
	return;
}

static int init_demo(struct demo *d) {
	if (m9p_init(&d->ctx, send_response, demo_time, d, d->response, sizeof(d->response)))
		return -1;
	return m9p_mkdir(&d->ctx, NULL, "root", 0555, &d->root) ||
	       m9p_mkdir(&d->ctx, &d->root, "dev", 0555, &d->dev) ||
	       m9p_mkfile(&d->ctx, &d->root, "hello", 0444, &read_api, &d->hello) ||
	       m9p_mkfile(&d->ctx, &d->dev, "led", 0666, &rw_api, &d->led) ||
	       m9p_mkfile(&d->ctx, &d->dev, "counter", 0666, &rw_api, &d->counter) ||
	       m9p_mkfile(&d->ctx, &d->dev, "clock", 0444, &read_api, &d->clock);
}

static uint32_t frame_size(const uint8_t *p) {
	return (uint32_t) p[0] | (uint32_t) p[1] << 8 |
	       (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24;
}

static void serve(struct demo *d) {
	uint8_t input[MSIZE];
	uint32_t used = 0;
	int negotiated = 0;
	while (!d->failed) {
		ssize_t n = recv(d->socket, input + used, sizeof(input) - used, 0);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		used += (uint32_t) n;
		while (used >= 4) {
			uint32_t size = frame_size(input);
			uint32_t consumed;
			if (size < 7 || size > d->ctx.msize || size > sizeof(input)) {
				fprintf(stderr, "Invalid frame size: %u\n", size);
				return;
			}
			if (used < size)
				break;
			/* This demo accepts only a single version negotiation per session.
			 * Guard the provisional library against undersized msize. */
			if (input[4] == 100 && (negotiated || size < 13 || frame_size(input + 7) < 217)) {
				fprintf(stderr, "Invalid Tversion\n");
				return;
			}
			if (input[4] == 100)
				negotiated = 1;
			consumed = m9p_feed(&d->ctx, input, size);
			if (consumed != size || d->failed)
				return;
			used -= consumed;
			memmove(input, input + consumed, used);
		}
	}
}

int main(int argc, char **argv) {
	static struct demo d;
	struct sockaddr_in addr = { .sin_family = AF_INET };
	const char *host = argc > 1 ? argv[1] : "127.0.0.1";
	char *end;
	long port = argc > 2 ? strtol(argv[2], &end, 10) : 5640;
	int listener, yes = 1;

	if (argc > 3 || (argc > 2 && (*end || end == argv[2])) ||
	    port < 1 || port > 65535 || inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
		fprintf(stderr, "Usage: %s [address [port]]\n", argv[0]);
		return EXIT_FAILURE;
	}
	addr.sin_port = htons((uint16_t) port);
	signal(SIGPIPE, SIG_IGN);
	listener = socket(AF_INET, SOCK_STREAM, 0);
	if (listener < 0) {
		perror("socket");
		return EXIT_FAILURE;
	}
	setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
	if (bind(listener, (struct sockaddr *) &addr, sizeof(addr)) < 0 ||
	    listen(listener, 4) < 0) {
		perror("bind/listen");
		close(listener);
		return EXIT_FAILURE;
	}
	printf("mini9p demo listening on %s:%ld\n", host, port);
	for (;;) {
		d.socket = accept(listener, NULL, NULL);
		if (d.socket < 0) {
			if (errno == EINTR)
				continue;
			perror("accept");
			break;
		}
		d.failed = 0;
		if (init_demo(&d)) {
			fprintf(stderr, "error: cannot initialize mini9p\n");
			close(d.socket);
			break;
		}
		puts("Client connected");
		serve(&d);
		close(d.socket);
		puts("Client disconnected");
	}
	close(listener);
	return EXIT_FAILURE;
}
