// SPDX-License-Identifier: GPL-3.0-only
/* A single event loop serialises frame decisions, reloads and IQ transactions. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include "aiq.h"

/* Reserve room for the request/reply wrapper around a complete IQ file. */
#define PACKET_LIMIT (IQ_LIMIT + 2048)

struct store {
	const char *folder;
	struct iq_profile *factory[SENSOR_COUNT], *active[SENSOR_COUNT], *trial;
	char errors[SENSOR_COUNT][IQ_ERR];
	int64_t deadline;
};

struct engine {
	struct store db;
	struct aiq algorithm;
	struct meta_queue stats, params;
	struct redmi_isp_stats last;
	int64_t last_frame;
	uint32_t focus_request;
	bool prepared;
};

static int64_t now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static char *filename(const char *dir, int slot, const char *ext)
{
	char *path = NULL;

	if (asprintf(&path, "%s/%s.%s", dir, sensor_names[slot], ext) < 0)
		return NULL;
	return path;
}

static int atomic_write(const char *path, json_t *doc)
{
	char *temp = NULL;
	int ret = 0;

	if (asprintf(&temp, "%s.XXXXXX", path) < 0)
		return -ENOMEM;
	int fd = mkostemp(temp, O_CLOEXEC);
	if (fd < 0) {
		ret = -errno;
		goto out;
	}
	if (json_dumpfd(doc, fd, IQ_CANONICAL) != 0 || write(fd, "\n", 1) != 1)
		ret = -EIO;
	if (!ret && fsync(fd) < 0)
		ret = -errno;
	if (close(fd) < 0 && !ret)
		ret = -errno;
	if (!ret && rename(temp, path) < 0)
		ret = -errno;
	if (ret)
		unlink(temp);
out:
	free(temp);
	return ret;
}

static void release(struct store *db)
{
	for (int slot = 0; slot < SENSOR_COUNT; ++slot) {
		if (db->active[slot] != db->factory[slot])
			iq_free(db->active[slot]);
		iq_free(db->factory[slot]);
	}
	iq_free(db->trial);
}

static void stop_trial(struct engine *e)
{
	if (!e->db.trial)
		return;
	if (e->algorithm.profile == e->db.trial) {
		e->prepared = false;
		e->algorithm.profile = NULL;
	}
	iq_free(e->db.trial);
	e->db.trial = NULL;
}

static void activate(struct engine *e, struct iq_profile *profile)
{
	struct store *db = &e->db;
	unsigned slot = profile->slot;
	struct iq_profile *old = db->active[slot];

	db->errors[slot][0] = 0;
	if (profile == old)
		return;
	if (old && !strcmp(old->digest, profile->digest)) {
		if (profile != db->factory[slot])
			iq_free(profile);
		return;
	}
	if (e->algorithm.profile == old) {
		e->prepared = false;
		e->algorithm.profile = NULL;
	}
	db->active[slot] = profile;
	if (old != db->factory[slot])
		iq_free(old);
	fprintf(stderr, "%s loaded IQ %.12s\n", sensor_names[slot], profile->digest);
}

static bool load_local(struct engine *e, int slot)
{
	struct store *db = &e->db;
	struct iq_profile *iq;
	char *path = filename(db->folder, slot, "json");
	char *error = db->errors[slot];
	struct stat st;

	if (!path) {
		snprintf(error, IQ_ERR, "IQ path allocation failed");
		return false;
	}
	if (lstat(path, &st) < 0 && errno == ENOENT)
		iq = db->factory[slot];
	else
		iq = iq_load(path, slot, error);
	free(path);
	if (!iq) {
		fprintf(stderr, "%s kept last valid IQ, %s\n", sensor_names[slot], error);
		return false;
	}
	activate(e, iq);
	return true;
}

static bool load_factory(struct engine *e, const char *defaults)
{
	for (int i = 0; i < SENSOR_COUNT; i++) {
		char error[IQ_ERR];
		char *path = filename(defaults, i, "json");

		if (!path)
			return false;
		e->db.factory[i] = iq_load(path, i, error);
		if (!e->db.factory[i]) {
			fprintf(stderr, "%s: %s\n", path, error);
			free(path);
			return false;
		}
		free(path);
		activate(e, e->db.factory[i]);
	}
	return true;
}

static json_t *failure(const char *reason)
{
	return json_pack("{s:s}", "error", reason);
}

static json_t *status(struct engine *e)
{
	json_auto_t *profiles = json_object();
	json_auto_t *errors = json_object();
	json_auto_t *frame = NULL;
	struct store *db = &e->db;

	for (int i = 0; i < SENSOR_COUNT; i++) {
		json_object_set_new(profiles, sensor_names[i], json_string(db->active[i]->digest));
		if (db->errors[i][0])
			json_object_set_new(errors, sensor_names[i], json_string(db->errors[i]));
	}
	if (e->prepared && now_ms() - e->last_frame < 1000) {
		const struct redmi_isp_stats *st = &e->last;
		const struct redmi_isp_settings *p = &st->settings;
		const struct aiq *a = &e->algorithm;
		const struct iq_profile *iq = a->profile;
		bool applied = (st->flags & REDMI_APPLIED) && p->profile == iq->base.settings.profile;
		json_auto_t *hist = json_array();

		for (int j = 0; j < 16; j++)
			json_array_append_new(hist, json_integer(st->histogram[j]));
		frame = json_pack("{s:s,s:I,s:I,s:I,s:s?,s:i,s:i,s:i,s:i,s:[i,i,i],s:i,"
				  "s:i,s:i,s:i,s:f,s:f,s:b,s:i,s:O,s:i,s:i,s:[i,i,i]}",
				  "sensor", sensor_names[p->slot], "stream", (json_int_t)p->stream,
				  "frame", (json_int_t)st->frame, "source_frame", (json_int_t)p->sequence,
				  "applied", applied ? iq->digest : NULL, "exposure_lines", p->exposure,
				  "analogue", p->analogue, "digital", p->digital, "focus", p->focus,
				  "wb", p->red, p->green, p->blue, "lsc", p->lsc, "iso", a->iso,
				  "calibration", st->calibration.valid, "ae_row", a->index,
				  "level", a->level, "target_luma", a->ae_target,
				  "af_locked", a->af.locked, "auto", st->flags & 7,
				  "histogram", hist, "lv", a->lv, "cct", a->cct,
				  "hlr", p->hlr & 31, (p->hlr >> 8) & 31, (p->hlr >> 16) & 7);
		const struct af_state *af = &a->af;
		const char *state = p->slot ? "fixed" : !(st->flags & REDMI_AF_AUTO) ? "manual" :
				    af->locked ? "locked" : af->failed ? "failed" : "searching";
		json_object_set_new(frame, "af", json_pack("{s:s,s:I,s:i,s:i}", "state", state,
				    "request", (json_int_t)af->request, "x", af->x, "y", af->y));
	}
	int64_t remaining = db->deadline - now_ms();
	return json_pack("{s:O,s:O,s:O?,s:s?,s:s?,s:i}", "profiles", profiles, "errors", errors,
			 "frame", frame, "trial", db->trial ? sensor_names[db->trial->slot] : NULL,
			 "trial_digest", db->trial ? db->trial->digest : NULL,
			 "remaining_ms", db->trial && remaining > 0 ? (int)remaining : 0);
}

static json_t *profile_reply(const struct iq_profile *iq, const char *backup, bool read)
{
	json_t *reply = json_pack("{s:s,s:s,s:b}", "sensor", sensor_names[iq->slot],
				  "digest", iq->digest, "backup", !access(backup, R_OK));
	if (read)
		json_object_set(reply, "document", iq->doc);
	return reply;
}

static json_t *change(struct engine *e, int slot, const char *action, json_t *request,
		      const char *path, const char *backup)
{
	struct store *db = &e->db;
	const char *expected = json_string_value(json_object_get(request, "expected"));
	struct iq_profile *new;
	char error[IQ_ERR];

	if (!strcmp(action, "read"))
		return profile_reply(db->active[slot], backup, true);
	if (!strcmp(action, "defaults"))
		return profile_reply(db->factory[slot], backup, true);
	if (!strcmp(action, "validate")) {
		new = iq_parse(json_object_get(request, "document"), slot, error);
		if (!new)
			return failure(error);
		json_t *reply = profile_reply(new, backup, false);
		iq_free(new);
		return reply;
	}
	if (!strcmp(action, "cancel")) {
		if (db->trial && (db->trial->slot != (unsigned)slot || !expected ||
				  strcmp(db->trial->digest, expected)))
			return failure("Another trial is active");
		stop_trial(e);
		return profile_reply(db->active[slot], backup, false);
	}
	bool deploy = !strcmp(action, "deploy");
	bool restore = !strcmp(action, "factory") || !strcmp(action, "rollback");
	if (db->trial && (!deploy || db->trial->slot != (unsigned)slot))
		return failure("A trial is already active");
	bool valid = load_local(e, slot);
	if (!valid && !restore)
		return failure(db->errors[slot]);
	struct iq_profile *current = db->active[slot];
	if (!expected || strcmp(current->digest, expected))
		return failure("The tablet profile changed. Read it again before applying.");
	if (!strcmp(action, "rollback"))
		new = iq_load(backup, slot, error);
	else if (!strcmp(action, "factory"))
		new = db->factory[slot];
	else if (deploy || !strcmp(action, "trial"))
		new = iq_parse(json_object_get(request, "document"), slot, error);
	else
		return failure("Unknown operation");
	if (!new)
		return failure(error);
	if (db->trial && strcmp(new->digest, db->trial->digest)) {
		iq_free(new);
		return failure("Cancel the current trial before deploying different settings");
	}
	if (!strcmp(action, "trial")) {
		db->trial = new;
		db->deadline = now_ms() + 30000;
		return profile_reply(new, backup, false);
	}
	if (!valid || strcmp(new->digest, current->digest)) {
		int ret = 0;

		if (mkdir(db->folder, 0750) < 0 && errno != EEXIST)
			ret = -errno;
		if (!ret && valid)
			ret = atomic_write(backup, current->doc);
		if (!ret)
			ret = atomic_write(path, new->doc);
		if (ret) {
			if (new != db->factory[slot])
				iq_free(new);
			return failure(strerror(-ret));
		}
		int dir = open(db->folder, O_DIRECTORY | O_RDONLY | O_CLOEXEC);
		if (dir >= 0) {
			if (fsync(dir))
				perror("fsync IQ directory");
			close(dir);
		}
	}
	stop_trial(e);
	activate(e, new);
	return profile_reply(db->active[slot], backup, false);
}

static json_t *focus(struct engine *e, int slot, json_t *req)
{
	json_int_t stream, x, y;

	if (json_object_size(req) != 5 ||
	    json_unpack(req, "{s:I,s:I,s:I}", "stream", &stream, "x", &x, "y", &y) ||
	    x < 0 || x > UINT16_MAX || y < 0 || y > UINT16_MAX)
		return failure("Expected stream and integer coordinates in [0,65535]");
	if (slot || !e->prepared || e->last.settings.slot || now_ms() - e->last_frame > 250 ||
	    stream != e->last.settings.stream || !(e->last.flags & REDMI_AF_AUTO))
		return failure("Rear autofocus is not active on this stream");
	if (!++e->focus_request)
		e->focus_request++;
	aiq_focus_at(&e->algorithm, e->focus_request, x, y);
	return json_pack("{s:I,s:I}", "stream", stream, "request", (json_int_t)e->focus_request);
}

static json_t *handle(struct engine *e, const char *buf, size_t size)
{
	json_error_t parse;
	json_auto_t *req = json_loadb(buf, size, JSON_REJECT_DUPLICATES, &parse);
	if (!req)
		return failure(parse.text);
	const char *action = json_string_value(json_object_get(req, "action"));
	if (!action)
		return failure("No action");
	if (!strcmp(action, "status"))
		return status(e);
	int slot = sensor_id(json_string_value(json_object_get(req, "sensor")));
	if (slot < 0)
		return failure("Unknown sensor");
	if (!strcmp(action, "focus"))
		return focus(e, slot, req);
	char *path = filename(e->db.folder, slot, "json");
	char *backup = filename(e->db.folder, slot, "previous");
	json_t *reply = path && backup ? change(e, slot, action, req, path, backup) : NULL;

	free(path);
	free(backup);
	return reply;
}

static int process(struct engine *e)
{
	struct redmi_isp_stats st;
	int ret = meta_read(&e->stats, &st);

	if (ret)
		return ret;
	unsigned slot = st.settings.slot;
	bool starting = !e->prepared || e->last.settings.stream != st.settings.stream;
	if (starting)
		load_local(e, slot);
	const struct iq_profile *profile = e->db.active[slot];
	if (e->db.trial && e->db.trial->slot == slot)
		profile = e->db.trial;
	if (starting || e->algorithm.profile != profile) {
		aiq_prepare(&e->algorithm, profile, &st);
		fprintf(stderr, "stream %u %s IQ %.12s calibration=%#x LSC=%u\n",
			st.settings.stream, sensor_names[slot], profile->digest,
			st.calibration.valid, e->algorithm.params.settings.lsc);
		e->prepared = true;
	}
	e->last = st;
	e->last_frame = now_ms();
	const struct redmi_isp_params *p = aiq_process(&e->algorithm, &st);
	return p ? meta_write(&e->params, p) : -EPROTO;
}

static int local_socket(const char *path, bool server)
{
	struct sockaddr_un addr = { .sun_family = AF_UNIX };

	if (strlen(path) >= sizeof(addr.sun_path))
		return -ENAMETOOLONG;
	strcpy(addr.sun_path, path);
	int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -errno;
	int ret;
	if (server) {
		unlink(path);
		ret = bind(fd, (struct sockaddr *)&addr, sizeof(addr));
		if (!ret)
			ret = chmod(path, 0660);
		if (!ret)
			ret = listen(fd, 8);
	} else {
		ret = connect(fd, (struct sockaddr *)&addr, sizeof(addr));
	}
	if (ret < 0) {
		ret = -errno;
		close(fd);
		return ret;
	}
	return fd;
}

static int client_request(const char *path)
{
	char *buf = malloc(PACKET_LIMIT + 1);
	if (!buf)
		return -ENOMEM;
	size_t len = fread(buf, 1, PACKET_LIMIT + 1, stdin);
	int ret = -EMSGSIZE;
	if (len && len <= PACKET_LIMIT && !ferror(stdin)) {
		int fd = local_socket(path, false);
		if (fd < 0) {
			ret = fd;
		} else {
			alarm(5);
			ret = -EIO;
			if (send(fd, buf, len, MSG_NOSIGNAL) == (ssize_t)len) {
				ssize_t size = recv(fd, buf, PACKET_LIMIT + 1, 0);

				if (size > 0 && size <= PACKET_LIMIT &&
				    fwrite(buf, 1, size, stdout) == (size_t)size) {
					putchar('\n');
					ret = 0;
				}
			}
			close(fd);
		}
	}
	free(buf);
	return ret;
}

static void serve(struct engine *e, int fd, char *buf)
{
	ssize_t len = recv(fd, buf, PACKET_LIMIT + 1, MSG_DONTWAIT);
	if (len <= 0)
		return;
	json_auto_t *reply = len > PACKET_LIMIT ? failure("Request too large") : handle(e, buf, len);
	if (!reply)
		return;
	size_t size = json_dumpb(reply, buf, PACKET_LIMIT, IQ_CANONICAL);
	if (size && size <= PACKET_LIMIT)
		send(fd, buf, size, MSG_NOSIGNAL | MSG_DONTWAIT);
}

static int run_loop(struct engine *e, int server, int signals)
{
	enum { STATS_FD, CONTROL_FD, SIGNAL_FD, FIRST_CLIENT };
	struct pollfd fds[FIRST_CLIENT + 8] = {
		{ e->stats.fd, POLLIN, 0 }, { server, POLLIN, 0 }, { signals, POLLIN, 0 },
	};
	int64_t expires[ARRAY_LEN(fds)] = {};
	char *buf = malloc(PACKET_LIMIT + 1);
	int ret = 0;

	if (!buf)
		return -ENOMEM;
	for (unsigned i = FIRST_CLIENT; i < ARRAY_LEN(fds); i++)
		fds[i].fd = -1;
	for (;;) {
		int timeout = -1;
		int64_t now = now_ms();

		if (e->db.trial && now >= e->db.deadline)
			stop_trial(e);
		if (e->db.trial)
			timeout = e->db.deadline - now;
		for (unsigned i = FIRST_CLIENT; i < ARRAY_LEN(fds); i++) {
			if (fds[i].fd < 0)
				continue;
			if (expires[i] <= now) {
				close(fds[i].fd);
				fds[i].fd = -1;
			} else if (timeout < 0 || expires[i] - now < timeout) {
				timeout = expires[i] - now;
			}
		}
		if (poll(fds, ARRAY_LEN(fds), timeout) < 0) {
			if (errno == EINTR)
				continue;
			ret = -errno;
			break;
		}
		if (fds[SIGNAL_FD].revents) {
			struct signalfd_siginfo si;

			if (read(signals, &si, sizeof(si)) != sizeof(si) || si.ssi_signo != SIGHUP)
				break;
			for (int slot = 0; slot < SENSOR_COUNT; slot++)
				load_local(e, slot);
		}
		if (fds[STATS_FD].revents) {
			ret = process(e);
			if (ret && ret != -EAGAIN)
				break;
			ret = 0;
		}
		for (unsigned i = FIRST_CLIENT; i < ARRAY_LEN(fds); ++i) {
			if (fds[i].fd >= 0 && fds[i].revents) {
				serve(e, fds[i].fd, buf);
				close(fds[i].fd);
				fds[i].fd = -1;
			}
		}
		if (fds[CONTROL_FD].revents & POLLIN) {
			int client = accept4(server, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
			if (client < 0)
				continue;
			unsigned i = FIRST_CLIENT;
			while (i < ARRAY_LEN(fds) && fds[i].fd >= 0)
				i++;
			if (i == ARRAY_LEN(fds)) {
				close(client);
				continue;
			}
			fds[i] = (struct pollfd){ client, POLLIN, 0 };
			expires[i] = now_ms() + 1000;
		}
	}
	for (unsigned i = FIRST_CLIENT; i < ARRAY_LEN(fds); ++i)
		if (fds[i].fd >= 0)
			close(fds[i].fd);
	free(buf);
	return ret;
}

static int run(struct engine *e, const char *socket_path)
{
	sigset_t mask;
	int server = -1, signals = -1;

	sigemptyset(&mask);
	sigaddset(&mask, SIGINT);
	sigaddset(&mask, SIGTERM);
	sigaddset(&mask, SIGHUP);
	if (sigprocmask(SIG_BLOCK, &mask, NULL) < 0)
		return -errno;
	signals = signalfd(-1, &mask, SFD_CLOEXEC);
	if (signals < 0)
		return -errno;
	int ret = meta_open(&e->stats, V4L2_BUF_TYPE_META_CAPTURE);
	if (ret)
		goto close;
	ret = meta_open(&e->params, V4L2_BUF_TYPE_META_OUTPUT);
	if (ret)
		goto close;
	server = local_socket(socket_path, true);
	if (server < 0) {
		ret = server;
		goto close;
	}
	ret = run_loop(e, server, signals);
	unlink(socket_path);
	close(server);
close:
	meta_close(&e->params);
	meta_close(&e->stats);
	close(signals);
	return ret;
}

static int validate_stdin(void)
{
	char error[IQ_ERR] = {};
	json_error_t parse;
	char *buf = malloc(IQ_LIMIT + 1);
	if (!buf)
		return 1;
	size_t n = fread(buf, 1, IQ_LIMIT + 1, stdin);
	if (n > IQ_LIMIT || ferror(stdin)) {
		fprintf(stderr, "Expected IQ JSON up to %u bytes\n", IQ_LIMIT);
		free(buf);
		return 1;
	}
	json_auto_t *doc = json_loadb(buf, n, JSON_REJECT_DUPLICATES, &parse);
	free(buf);
	int slot = sensor_id(json_string_value(json_object_get(doc, "sensor")));
	struct iq_profile *p = doc ? iq_parse(doc, slot, error) : NULL;

	if (!p) {
		fprintf(stderr, "%s\n", doc ? error : parse.text);
		return 1;
	}
	puts(p->digest);
	iq_free(p);
	return 0;
}

int main(int argc, char **argv)
{
	static const struct option options[] = {
		{ "defaults", required_argument, NULL, 'd' },
		{ "iq-dir", required_argument, NULL, 'i' },
		{ "socket", required_argument, NULL, 's' },
		{ "check", no_argument, NULL, 'c' },
		{ "request", no_argument, NULL, 'r' },
		{ "validate", no_argument, NULL, 'v' },
		{ "help", no_argument, NULL, 'h' },
		{}
	};
	const char *defaults = "iqfiles", *folder = IQ_FOLDER, *path = IQ_SOCKET;
	int option, action = 0, ret;

	while ((option = getopt_long(argc, argv, "", options, NULL)) != -1) {
		switch (option) {
		case 'd': defaults = optarg; break;
		case 'i': folder = optarg; break;
		case 's': path = optarg; break;
		case 'r': case 'v': case 'c':
			if (action)
				return 2;
			action = option;
			break;
		default:
			puts("redmiaiq [--defaults DIR] [--iq-dir DIR] [--socket PATH] "
			     "[--check | --validate | --request]");
			return option == 'h' ? 0 : 2;
		}
	}
	if (optind != argc)
		return 2;
	if (action == 'v')
		return validate_stdin();
	if (action == 'r') {
		ret = client_request(path);
	} else {
		struct engine *e = calloc(1, sizeof(*e));

		if (!e)
			return 1;
		e->stats.fd = e->params.fd = -1;
		e->db.folder = folder;
		ret = -EINVAL;
		if (load_factory(e, defaults)) {
			bool valid = true;
			for (int slot = 0; slot < SENSOR_COUNT; slot++)
				valid &= load_local(e, slot);
			ret = action == 'c' ? (valid ? 0 : -EINVAL) : run(e, path);
		}
		release(&e->db);
		free(e);
	}
	if (ret)
		fprintf(stderr, "redmiaiq: %s\n", strerror(-ret));
	return ret ? 1 : 0;
}
