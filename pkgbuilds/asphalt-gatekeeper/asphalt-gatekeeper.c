// SPDX-License-Identifier: GPL-2.0-only
/*
 * Hardware-enforced Gatekeeper CLI backed by Qualcomm SM8475 QTEE (keymaster64)
 * and UFS RPMB via /dev/qseecom_lite and /dev/bsg/<rpmb-wlun>.
 */

#define _GNU_SOURCE
#include <cbor.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <limits.h>
#include <linux/bsg.h>
#include <linux/ioctl.h>
#include <linux/types.h>
#include <scsi/sg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#define DEV_QSEECOM_LITE		"/dev/qseecom_lite"
#define DEFAULT_RPMB_BSG		"/dev/bsg/0:0:0:49476"
#define DEFAULT_LINUX_GK_UID		0x4C494E58U
#define MAX_PIN_LEN			256U
#define MAX_HANDLE_LEN			256U
#define RPMB_SHM_MAX			(28U * 1024U)

#define LISTENER_ID_RPMB		0x2000U
#define LISTENER_ID_FILE		0x000aU

#define TZ_RPMB_CMD_READ		0x102U
#define TZ_RPMB_CMD_WRITE		0x103U

#define RPMB_MSG_TYPE_CNT_READ		0x0002U
#define RPMB_MSG_TYPE_DATA_WRITE	0x0003U
#define RPMB_MSG_TYPE_DATA_READ		0x0004U
#define RPMB_MSG_TYPE_RESULT_READ	0x0005U

#define KEYMASTER_GET_VERSION		0x00000200U
#define KM_NEW_GET_HMAC_SHARING_PARAMS	0x0000220eU
#define KM_NEW_COMPUTE_SHARING_HMAC	0x0000220fU
#define GK_NEW_ENROLL			0x00021001U
#define GK_NEW_VERIFY			0x00021002U
#define GK_NEW_DELETE_USER		0x00021003U

#define EXIT_OK				0
#define EXIT_ERR			1
#define EXIT_INVALID			2
#define EXIT_RETRY			3

struct qseecom_lite_step {
	__u32 op;
	__u32 id;
	__s32 status;
	__u32 req_len;
	__u32 rsp_len;
	__u32 result;
	__u32 resp_type;
	__u32 cb_lid;
	__s64 scm_ret;
	__u64 req_ptr;
	__u64 rsp_ptr;
	__u32 cb_buf_max;
	__u32 cb_buf_len;
};

#define QSEECOM_LITE_IOCTL_STEP		_IOWR('Q', 1, struct qseecom_lite_step)

struct secret_pin {
	char buf[MAX_PIN_LEN + 2U];
	size_t len;
};

static bool g_verbose;

static uint16_t be16(const uint8_t *p)
{
	return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static uint32_t be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void harden_process(void)
{
	struct rlimit rl = { 0, 0 };

	(void)prctl(PR_SET_DUMPABLE, 0);
	(void)setrlimit(RLIMIT_CORE, &rl);
}

static int find_rpmb_bsg(char *out, size_t out_sz)
{
	DIR *dir;
	struct dirent *de;

	if (access(DEFAULT_RPMB_BSG, R_OK | W_OK) == 0) {
		snprintf(out, out_sz, "%s", DEFAULT_RPMB_BSG);
		return 0;
	}

	dir = opendir("/dev/bsg");
	if (!dir)
		return -1;

	while ((de = readdir(dir)) != NULL) {
		size_t n = strlen(de->d_name);
		if (n > 6 && strcmp(de->d_name + n - 6, ":49476") == 0) {
			snprintf(out, out_sz, "/dev/bsg/%s", de->d_name);
			closedir(dir);
			return 0;
		}
	}
	closedir(dir);
	errno = ENOENT;
	return -1;
}

static int rpmb_ufs_request_sense(int fd)
{
	uint8_t cdb[6] = { 0x03, 0x00, 0x00, 0x00, 0x12, 0x00 };
	uint8_t sense_data[18];
	uint8_t io_sense[96];
	struct sg_io_v4 io;

	if (fd < 0)
		return -1;
	memset(sense_data, 0, sizeof(sense_data));
	memset(io_sense, 0, sizeof(io_sense));
	memset(&io, 0, sizeof(io));
	io.guard = 'Q';
	io.protocol = BSG_PROTOCOL_SCSI;
	io.subprotocol = BSG_SUB_PROTOCOL_SCSI_CMD;
	io.request_len = sizeof(cdb);
	io.request = (uintptr_t)cdb;
	io.max_response_len = sizeof(io_sense);
	io.response = (uintptr_t)io_sense;
	io.din_xfer_len = sizeof(sense_data);
	io.din_xferp = (uintptr_t)sense_data;
	io.timeout = 5000;

	if (ioctl(fd, SG_IO, &io) < 0)
		return -1;
	if (g_verbose) {
		fprintf(stderr, "rpmb: REQUEST_SENSE key=0x%02x asc=0x%02x ascq=0x%02x\n",
			sense_data[2] & 0x0fU, sense_data[12], sense_data[13]);
	}
	return 0;
}

static int rpmb_bsg_sg_io(int fd, const uint8_t *cdb, uint32_t cdb_len,
			  const void *dout, uint32_t dout_len,
			  void *din, uint32_t din_len,
			  const char *tag, int retry_ua)
{
	uint8_t sense[96];
	struct sg_io_v4 io;
	int max_attempts = retry_ua ? 2 : 1;

	for (int attempt = 0; attempt < max_attempts; attempt++) {
		memset(sense, 0, sizeof(sense));
		memset(&io, 0, sizeof(io));
		io.guard = 'Q';
		io.protocol = BSG_PROTOCOL_SCSI;
		io.subprotocol = BSG_SUB_PROTOCOL_SCSI_CMD;
		io.request_len = cdb_len;
		io.request = (uintptr_t)cdb;
		io.max_response_len = sizeof(sense);
		io.response = (uintptr_t)sense;
		if (dout_len) {
			io.dout_xfer_len = dout_len;
			io.dout_xferp = (uintptr_t)dout;
		}
		if (din_len) {
			io.din_xfer_len = din_len;
			io.din_xferp = (uintptr_t)din;
		}
		io.timeout = 5000;

		if (ioctl(fd, SG_IO, &io) < 0 || io.driver_status ||
		    io.transport_status || io.device_status) {
			if (retry_ua && attempt == 0 && io.device_status == 2) {
				rpmb_ufs_request_sense(fd);
				continue;
			}
			fprintf(stderr, "rpmb: %s failed errno=%d drv=%u xport=%u dev=%u\n",
				tag, errno, io.driver_status,
				io.transport_status, io.device_status);
			return -1;
		}
		return 0;
	}
	return -1;
}

static void fill_sec_cdb(uint8_t cdb[12], uint8_t opcode, uint32_t xfer_bytes)
{
	cdb[0] = opcode;
	cdb[1] = 0xEC;
	cdb[2] = 0x00;
	cdb[3] = 0x01;
	cdb[4] = 0x00;
	cdb[5] = 0x00;
	cdb[6] = (uint8_t)((xfer_bytes >> 24) & 0xffU);
	cdb[7] = (uint8_t)((xfer_bytes >> 16) & 0xffU);
	cdb[8] = (uint8_t)((xfer_bytes >> 8) & 0xffU);
	cdb[9] = (uint8_t)(xfer_bytes & 0xffU);
	cdb[10] = 0x00;
	cdb[11] = 0x00;
}

static int rpmb_bsg_read_only(int fd, const uint8_t *req_frame,
			      uint8_t *resp_buf, uint32_t resp_frames)
{
	uint16_t msg_type = be16(req_frame + 510);
	uint32_t din_len;
	uint8_t cdb_out[12];
	uint8_t cdb_in[12];

	if (msg_type != RPMB_MSG_TYPE_CNT_READ &&
	    msg_type != RPMB_MSG_TYPE_DATA_READ) {
		fprintf(stderr, "rpmb: blocked non-read msg_type=0x%04x\n", msg_type);
		return -1;
	}
	if (fd < 0 || resp_frames == 0 || resp_frames > UINT32_MAX / 512U)
		return -1;

	din_len = resp_frames * 512U;
	fill_sec_cdb(cdb_out, 0xB5, 512U);
	fill_sec_cdb(cdb_in, 0xA2, din_len);

	if (rpmb_bsg_sg_io(fd, cdb_out, sizeof(cdb_out), req_frame, 512U,
			   NULL, 0, "BSG_READ_OUT", 1) < 0)
		return -1;
	if (rpmb_bsg_sg_io(fd, cdb_in, sizeof(cdb_in), NULL, 0,
			   resp_buf, din_len, "BSG_READ_IN", 0) < 0)
		return -1;

	if (g_verbose) {
		fprintf(stderr, "rpmb: READ type=0x%04x addr=0x%04x frames=%u res=0x%04x\n",
			msg_type, be16(req_frame + 504), resp_frames,
			be16(resp_buf + 508));
	}
	return 0;
}

static int rpmb_bsg_write(int fd, const uint8_t *req_frames, uint32_t num_frames,
			  uint32_t rel_write_count, uint8_t *resp_512)
{
	uint8_t result_req[512];
	uint8_t cdb_res_out[12];
	uint8_t cdb_res_in[12];

	if (fd < 0 || num_frames == 0 || num_frames > UINT32_MAX / 512U ||
	    !req_frames || !resp_512)
		return -1;

	/* Safety invariant: only allow authenticated data writes (0x0003), never Key Program (0x0001). */
	for (uint32_t i = 0; i < num_frames; i++) {
		uint16_t mt = be16(req_frames + i * 512U + 510);
		if (mt != RPMB_MSG_TYPE_DATA_WRITE) {
			fprintf(stderr, "rpmb: blocked forbidden write msg_type=0x%04x\n", mt);
			return -1;
		}
	}

	if (rel_write_count == 0 || rel_write_count > num_frames)
		rel_write_count = num_frames;

	memset(result_req, 0, sizeof(result_req));
	result_req[510] = (uint8_t)(RPMB_MSG_TYPE_RESULT_READ >> 8);
	result_req[511] = (uint8_t)(RPMB_MSG_TYPE_RESULT_READ & 0xffU);
	fill_sec_cdb(cdb_res_out, 0xB5, 512U);
	fill_sec_cdb(cdb_res_in, 0xA2, 512U);

	for (uint32_t off = 0; off < num_frames;) {
		uint32_t remaining = num_frames - off;
		uint32_t chunk_frames = (remaining < rel_write_count) ?
					remaining : rel_write_count;
		uint32_t chunk_bytes = chunk_frames * 512U;
		uint8_t cdb_write[12];

		fill_sec_cdb(cdb_write, 0xB5, chunk_bytes);
		if (rpmb_bsg_sg_io(fd, cdb_write, sizeof(cdb_write),
				   req_frames + off * 512U, chunk_bytes,
				   NULL, 0, "BSG_WRITE_OUT", 1) < 0)
			return -1;
		if (rpmb_bsg_sg_io(fd, cdb_res_out, sizeof(cdb_res_out),
				   result_req, 512U,
				   NULL, 0, "BSG_WRITE_RES_OUT", 0) < 0)
			return -1;
		if (rpmb_bsg_sg_io(fd, cdb_res_in, sizeof(cdb_res_in),
				   NULL, 0,
				   resp_512, 512U, "BSG_WRITE_RES_IN", 0) < 0)
			return -1;

		off += chunk_frames;
	}

	if (g_verbose) {
		fprintf(stderr, "rpmb: WRITE addr=0x%04x frames=%u res=0x%04x wc=%u\n",
			be16(req_frames + 504), num_frames,
			be16(resp_512 + 508), be32(resp_512 + 500));
	}
	return 0;
}

static int handle_rpmb(int bsg_fd, uint8_t *shm, size_t sz)
{
	uint32_t cmd_id, num_frames, buf_len, cmd_off, rel_write_count;
	int32_t status = -1;
	uint32_t out_len = 0;
	uint32_t out_off = 0x14U;

	if (!shm || sz < 0x18)
		return -1;

	memcpy(&cmd_id, shm + 0x00, 4);
	memcpy(&num_frames, shm + 0x04, 4);
	memcpy(&buf_len, shm + 0x08, 4);
	memcpy(&cmd_off, shm + 0x0c, 4);
	memcpy(&rel_write_count, shm + 0x14, 4);

	if (cmd_id == TZ_RPMB_CMD_READ &&
	    num_frames >= 1 && cmd_off >= 0x14U &&
	    cmd_off + 512U <= sz && num_frames <= (sz - 0x14U) / 512U) {
		uint8_t req_copy[512];
		size_t resp_bytes = (size_t)num_frames * 512U;
		uint8_t *tmp = malloc(resp_bytes);

		memcpy(req_copy, shm + cmd_off, 512U);
		if (tmp &&
		    rpmb_bsg_read_only(bsg_fd, req_copy, tmp, num_frames) == 0) {
			memcpy(shm + out_off, tmp, resp_bytes);
			status = 0;
			out_len = (uint32_t)resp_bytes;
		}
		free(tmp);
		memcpy(shm + 0x04, &status, 4);
		memcpy(shm + 0x08, &out_len, 4);
		memcpy(shm + 0x0c, &out_off, 4);
		return status;
	}

	if (cmd_id == TZ_RPMB_CMD_WRITE &&
	    num_frames >= 1 && cmd_off >= 0x14U &&
	    num_frames <= (sz - cmd_off) / 512U &&
	    buf_len >= num_frames * 512U) {
		size_t req_bytes = (size_t)num_frames * 512U;
		uint8_t *req_copy = malloc(req_bytes);
		uint8_t resp_512[512];

		if (req_copy) {
			memcpy(req_copy, shm + cmd_off, req_bytes);
			if (rpmb_bsg_write(bsg_fd, req_copy, num_frames,
					   rel_write_count, resp_512) == 0) {
				memcpy(shm + out_off, resp_512, 512U);
				status = 0;
				out_len = 512U;
			}
			free(req_copy);
		}
		memcpy(shm + 0x04, &status, 4);
		memcpy(shm + 0x08, &out_len, 4);
		memcpy(shm + 0x0c, &out_off, 4);
		return status;
	}

	memcpy(shm + 0x04, &status, 4);
	memcpy(shm + 0x08, &out_len, 4);
	memcpy(shm + 0x0c, &out_off, 4);
	return -1;
}

static int km_send(int qsee_fd, int bsg_fd, const void *req, uint32_t req_len,
		   uint8_t *rsp, uint32_t rsp_max, uint32_t *out_len)
{
	uint8_t xfer[RPMB_SHM_MAX];
	struct qseecom_lite_step step;

	memset(xfer, 0, sizeof(xfer));
	memset(&step, 0, sizeof(step));
	step.op = 0;
	step.id = 0;
	step.req_len = req_len;
	step.rsp_len = rsp_max;
	step.req_ptr = (uintptr_t)req;
	step.rsp_ptr = (uintptr_t)xfer;
	step.cb_buf_max = sizeof(xfer);

	if (ioctl(qsee_fd, QSEECOM_LITE_IOCTL_STEP, &step) < 0) {
		fprintf(stderr, "qseecom_lite op=0 failed: %s\n", strerror(errno));
		return -1;
	}

	for (int iter = 0; step.scm_ret == 0 && step.result == 1 && iter < 32; iter++) {
		struct qseecom_lite_step next;
		uint32_t lid = step.cb_lid;
		int32_t lstatus = -1;

		memset(&next, 0, sizeof(next));
		next.op = 1;
		next.id = lid;

		if (lid == LISTENER_ID_RPMB) {
			if (handle_rpmb(bsg_fd, xfer, step.cb_buf_len) == 0)
				lstatus = 0;
			next.req_ptr = (uintptr_t)xfer;
			next.req_len = step.cb_buf_len;
		} else {
			if (g_verbose)
				fprintf(stderr, "qseecom: unsupported listener 0x%x\n", lid);
			lstatus = -1;
		}

		next.status = lstatus;
		next.rsp_ptr = (uintptr_t)xfer;
		next.cb_buf_max = sizeof(xfer);
		if (ioctl(qsee_fd, QSEECOM_LITE_IOCTL_STEP, &next) < 0) {
			fprintf(stderr, "qseecom_lite op=1 failed: %s\n", strerror(errno));
			explicit_bzero(xfer, sizeof(xfer));
			return -1;
		}
		step = next;
	}

	if (step.scm_ret != 0 || step.result != 0) {
		fprintf(stderr, "keymaster64 SCM error: scm_ret=%lld result=%u\n",
			(long long)step.scm_ret, step.result);
		explicit_bzero(xfer, sizeof(xfer));
		return -1;
	}

	{
		uint32_t n = step.cb_buf_len < rsp_max ? step.cb_buf_len : rsp_max;
		memcpy(rsp, xfer, n);
		if (out_len)
			*out_len = n;
	}
	explicit_bzero(xfer, sizeof(xfer));
	return 0;
}

static int init_hmac_sharing(int qsee_fd, int bsg_fd)
{
	uint8_t req[80];
	uint8_t rsp[256];
	uint32_t got_len = 0;
	uint32_t cmd = KM_NEW_GET_HMAC_SHARING_PARAMS;
	int32_t st = -1;
	uint32_t rlen = 0;
	uint8_t seed[32];
	uint8_t nonce[32];
	static const uint8_t hdr[5] = { 0xa1, 0x18, 0x2b, 0x58, 0x40 };

	memcpy(req, &cmd, 4);
	if (km_send(qsee_fd, bsg_fd, req, 4, rsp, sizeof(rsp), &got_len) < 0 ||
	    got_len < 81)
		return -1;

	memcpy(&st, rsp, 4);
	memcpy(&rlen, rsp + 4, 4);
	if (st != 0 || rlen != 73 ||
	    rsp[8] != 0xa2 || rsp[11] != 0x58 || rsp[12] != 0x20 ||
	    rsp[47] != 0x58 || rsp[48] != 0x20) {
		fprintf(stderr, "unexpected GET_HMAC_SHARING_PARAMS response: st=%d len=%u\n",
			st, rlen);
		return -1;
	}
	memcpy(seed, rsp + 13, 32);
	memcpy(nonce, rsp + 49, 32);

	cmd = KM_NEW_COMPUTE_SHARING_HMAC;
	memcpy(req, &cmd, 4);
	memcpy(req + 4, hdr, sizeof(hdr));
	memcpy(req + 9, seed, 32);
	memcpy(req + 41, nonce, 32);
	if (km_send(qsee_fd, bsg_fd, req, 73, rsp, sizeof(rsp), &got_len) < 0 ||
	    got_len < 8)
		return -1;

	memcpy(&st, rsp, 4);
	if (st != 0) {
		fprintf(stderr, "COMPUTE_SHARING_HMAC failed: status=%d\n", st);
		return -1;
	}
	return 0;
}

static int read_pin_stdin(struct secret_pin *pin)
{
	size_t n = 0;
	int ch;

	memset(pin->buf, 0, sizeof(pin->buf));
	pin->len = 0;

	while (n < MAX_PIN_LEN + 2U) {
		ssize_t r = read(STDIN_FILENO, pin->buf + n, sizeof(pin->buf) - n);
		if (r < 0) {
			if (errno == EINTR)
				continue;
			fprintf(stderr, "read stdin failed: %s\n", strerror(errno));
			return -1;
		}
		if (r == 0)
			break;
		n += (size_t)r;
	}

	if (n == MAX_PIN_LEN + 2U) {
		uint8_t extra;
		if (read(STDIN_FILENO, &extra, 1) > 0) {
			fprintf(stderr, "PIN exceeds %u bytes\n", MAX_PIN_LEN);
			return -1;
		}
		/* Consume check */
		ch = (unsigned char)pin->buf[MAX_PIN_LEN + 1U];
		(void)ch;
	}

	if (n > 0 && pin->buf[n - 1] == '\n')
		n--;

	if (n == 0) {
		fprintf(stderr, "empty PIN\n");
		return -1;
	}
	if (n > MAX_PIN_LEN) {
		fprintf(stderr, "PIN exceeds %u bytes\n", MAX_PIN_LEN);
		return -1;
	}

	pin->len = n;
	return 0;
}

static bool map_add_checked(cbor_item_t *map, cbor_item_t *key, cbor_item_t *val)
{
	if (!key || !val || !cbor_map_add(map, (struct cbor_pair){ .key = key, .value = val })) {
		if (key)
			cbor_decref(&key);
		if (val)
			cbor_decref(&val);
		return false;
	}
	return true;
}

static int write_handle_atomic(const char *path, const uint8_t *data, size_t len)
{
	char tmp[PATH_MAX];
	int fd;
	size_t off = 0;

	if (snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp)) {
		fprintf(stderr, "handle path too long\n");
		return -1;
	}

	fd = open(tmp, O_CREAT | O_WRONLY | O_TRUNC, 0600);
	if (fd < 0) {
		fprintf(stderr, "open %s failed: %s\n", tmp, strerror(errno));
		return -1;
	}

	while (off < len) {
		ssize_t w = write(fd, data + off, len - off);
		if (w < 0) {
			if (errno == EINTR)
				continue;
			fprintf(stderr, "write %s failed: %s\n", tmp, strerror(errno));
			close(fd);
			unlink(tmp);
			return -1;
		}
		off += (size_t)w;
	}

	if (fsync(fd) < 0 || close(fd) < 0 || rename(tmp, path) < 0) {
		fprintf(stderr, "persist %s failed: %s\n", path, strerror(errno));
		unlink(tmp);
		return -1;
	}
	return 0;
}

static int read_handle_file(const char *path, uint8_t *buf, size_t max_len, size_t *out_len)
{
	struct stat st;
	int fd;
	size_t off = 0;

	fd = open(path, O_RDONLY);
	if (fd < 0) {
		fprintf(stderr, "open handle %s failed: %s\n", path, strerror(errno));
		return -1;
	}
	if (fstat(fd, &st) < 0 || st.st_size <= 0 || (size_t)st.st_size > max_len) {
		fprintf(stderr, "invalid handle size in %s\n", path);
		close(fd);
		return -1;
	}

	while (off < (size_t)st.st_size) {
		ssize_t r = read(fd, buf + off, (size_t)st.st_size - off);
		if (r < 0) {
			if (errno == EINTR)
				continue;
			fprintf(stderr, "read handle %s failed: %s\n", path, strerror(errno));
			close(fd);
			return -1;
		}
		if (r == 0)
			break;
		off += (size_t)r;
	}
	close(fd);
	if (off != (size_t)st.st_size) {
		fprintf(stderr, "short read from %s\n", path);
		return -1;
	}
	*out_len = off;
	return 0;
}

static int extract_cbor_bstr(const uint8_t *buf, size_t len, uint64_t target_key,
			     uint8_t *out, size_t max_len, size_t *out_len)
{
	struct cbor_load_result res;
	cbor_item_t *item = cbor_load(buf, len, &res);
	int rc = -1;

	if (!item || res.error.code != CBOR_ERR_NONE || !cbor_isa_map(item))
		goto out;

	for (size_t i = 0; i < cbor_map_size(item); i++) {
		struct cbor_pair pair = cbor_map_handle(item)[i];
		if (cbor_isa_uint(pair.key) &&
		    cbor_get_int(pair.key) == target_key &&
		    cbor_isa_bytestring(pair.value)) {
			size_t blen = cbor_bytestring_length(pair.value);
			if (blen > 0 && blen <= max_len) {
				memcpy(out, cbor_bytestring_handle(pair.value), blen);
				*out_len = blen;
				rc = 0;
				break;
			}
		}
	}

out:
	if (item)
		cbor_decref(&item);
	return rc;
}

static int cmd_status(int qsee_fd, int bsg_fd, const char *bsg_path)
{
	uint8_t req[64];
	uint8_t rsp[64];
	uint32_t got_len = 0;
	uint32_t cmd = KEYMASTER_GET_VERSION;
	int32_t st;
	uint32_t maj, min, tmaj, tmin;

	memset(req, 0, sizeof(req));
	memcpy(req, &cmd, 4);
	if (km_send(qsee_fd, bsg_fd, req, sizeof(req), rsp, sizeof(rsp), &got_len) < 0 ||
	    got_len < 20)
		return EXIT_ERR;

	memcpy(&st, rsp + 0, 4);
	memcpy(&maj, rsp + 4, 4);
	memcpy(&min, rsp + 8, 4);
	memcpy(&tmaj, rsp + 12, 4);
	memcpy(&tmin, rsp + 16, 4);
	if (st != 0) {
		fprintf(stderr, "KEYMASTER_GET_VERSION failed: status=%d\n", st);
		return EXIT_ERR;
	}
	printf("keymaster %u.%u ta=%u.%u bsg=%s\n", maj, min, tmaj, tmin, bsg_path);
	return EXIT_OK;
}

static int cmd_enroll(int qsee_fd, int bsg_fd, uint32_t uid, const char *handle_path)
{
	struct secret_pin pin;
	uint8_t req[512];
	uint8_t rsp[512];
	uint8_t handle[MAX_HANDLE_LEN];
	size_t handle_len = 0;
	uint8_t *cbor_buf = NULL;
	size_t cbor_cap = 0;
	size_t cbor_len = 0;
	uint32_t got_len = 0;
	int rc = EXIT_ERR;

	if (mlock(&pin, sizeof(pin)) != 0) {
		fprintf(stderr, "mlock failed: %s\n", strerror(errno));
		return EXIT_ERR;
	}
	if (read_pin_stdin(&pin) < 0)
		goto out_pin;

	if (init_hmac_sharing(qsee_fd, bsg_fd) < 0)
		goto out_pin;

	cbor_item_t *map = cbor_new_definite_map(2);
	if (!map ||
	    !map_add_checked(map, cbor_build_uint8(3), cbor_build_uint64(uid)) ||
	    !map_add_checked(map, cbor_build_uint8(8),
			     cbor_build_bytestring((const uint8_t *)pin.buf, pin.len))) {
		if (map)
			cbor_decref(&map);
		goto out_pin;
	}

	cbor_len = cbor_serialize_alloc(map, &cbor_buf, &cbor_cap);
	cbor_decref(&map);
	if (!cbor_buf || 4 + cbor_len > sizeof(req))
		goto out_cbor;

	{
		uint32_t cmd = GK_NEW_ENROLL;
		int32_t st = -1;
		uint32_t rlen = 0;

		memcpy(req, &cmd, 4);
		memcpy(req + 4, cbor_buf, cbor_len);
		if (km_send(qsee_fd, bsg_fd, req, (uint32_t)(4 + cbor_len),
			    rsp, sizeof(rsp), &got_len) < 0 || got_len < 8)
			goto out_req;

		memcpy(&st, rsp, 4);
		memcpy(&rlen, rsp + 4, 4);
		if (st != 0 || rlen == 0 || rlen > got_len - 8) {
			fprintf(stderr, "GK_NEW_ENROLL failed: status=%d\n", st);
			goto out_req;
		}
		if (extract_cbor_bstr(rsp + 8, rlen, 6, handle, sizeof(handle),
				      &handle_len) < 0) {
			fprintf(stderr, "GK_NEW_ENROLL missing password handle\n");
			goto out_req;
		}
		if (write_handle_atomic(handle_path, handle, handle_len) < 0)
			goto out_req;

		printf("ENROLLED uid=0x%08x handle=%s (%zu bytes)\n",
		       uid, handle_path, handle_len);
		rc = EXIT_OK;
	}

out_req:
	explicit_bzero(req, sizeof(req));
	explicit_bzero(rsp, sizeof(rsp));
	explicit_bzero(handle, sizeof(handle));
out_cbor:
	if (cbor_buf) {
		explicit_bzero(cbor_buf, cbor_cap);
		free(cbor_buf);
	}
out_pin:
	explicit_bzero(&pin, sizeof(pin));
	munlock(&pin, sizeof(pin));
	return rc;
}

static int cmd_verify(int qsee_fd, int bsg_fd, uint32_t uid, const char *handle_path)
{
	struct secret_pin pin;
	uint8_t handle[MAX_HANDLE_LEN];
	size_t handle_len = 0;
	uint8_t req[1024];
	uint8_t rsp[512];
	uint8_t *cbor_buf = NULL;
	size_t cbor_cap = 0;
	size_t cbor_len = 0;
	uint64_t challenge = 0;
	uint32_t got_len = 0;
	int rc = EXIT_ERR;

	if (read_handle_file(handle_path, handle, sizeof(handle), &handle_len) < 0)
		return EXIT_ERR;

	if (mlock(&pin, sizeof(pin)) != 0) {
		fprintf(stderr, "mlock failed: %s\n", strerror(errno));
		return EXIT_ERR;
	}
	if (read_pin_stdin(&pin) < 0)
		goto out_pin;

	if (getrandom(&challenge, sizeof(challenge), 0) != sizeof(challenge) ||
	    challenge == 0) {
		fprintf(stderr, "getrandom failed\n");
		goto out_pin;
	}

	if (init_hmac_sharing(qsee_fd, bsg_fd) < 0)
		goto out_pin;

	cbor_item_t *map = cbor_new_definite_map(4);
	if (!map ||
	    !map_add_checked(map, cbor_build_uint8(3), cbor_build_uint64(uid)) ||
	    !map_add_checked(map, cbor_build_uint8(4), cbor_build_uint64(challenge)) ||
	    !map_add_checked(map, cbor_build_uint8(6),
			     cbor_build_bytestring(handle, handle_len)) ||
	    !map_add_checked(map, cbor_build_uint8(9),
			     cbor_build_bytestring((const uint8_t *)pin.buf, pin.len))) {
		if (map)
			cbor_decref(&map);
		goto out_pin;
	}

	cbor_len = cbor_serialize_alloc(map, &cbor_buf, &cbor_cap);
	cbor_decref(&map);
	if (!cbor_buf || 4 + cbor_len > sizeof(req))
		goto out_cbor;

	{
		uint32_t cmd = GK_NEW_VERIFY;
		int32_t st = -1;

		memcpy(req, &cmd, 4);
		memcpy(req + 4, cbor_buf, cbor_len);
		if (km_send(qsee_fd, bsg_fd, req, (uint32_t)(4 + cbor_len),
			    rsp, sizeof(rsp), &got_len) < 0 || got_len < 4)
			goto out_req;

		memcpy(&st, rsp, 4);
		if (st == 0) {
			printf("OK\n");
			rc = EXIT_OK;
		} else if (st > 0) {
			fprintf(stderr, "RETRY %d\n", st);
			rc = EXIT_RETRY;
		} else {
			fprintf(stderr, "INVALID\n");
			rc = EXIT_INVALID;
		}
	}

out_req:
	explicit_bzero(req, sizeof(req));
	explicit_bzero(rsp, sizeof(rsp));
out_cbor:
	if (cbor_buf) {
		explicit_bzero(cbor_buf, cbor_cap);
		free(cbor_buf);
	}
out_pin:
	explicit_bzero(&pin, sizeof(pin));
	munlock(&pin, sizeof(pin));
	explicit_bzero(handle, sizeof(handle));
	return rc;
}

static int cmd_delete_user(int qsee_fd, int bsg_fd, uint32_t uid)
{
	uint8_t req[64];
	uint8_t rsp[256];
	uint8_t *cbor_buf = NULL;
	size_t cbor_cap = 0;
	size_t cbor_len = 0;
	uint32_t got_len = 0;
	uint32_t cmd = GK_NEW_DELETE_USER;
	int32_t st = -1;
	int rc = EXIT_ERR;

	cbor_item_t *map = cbor_new_definite_map(1);
	if (!map || !map_add_checked(map, cbor_build_uint8(3), cbor_build_uint64(uid))) {
		if (map)
			cbor_decref(&map);
		return EXIT_ERR;
	}

	cbor_len = cbor_serialize_alloc(map, &cbor_buf, &cbor_cap);
	cbor_decref(&map);
	if (!cbor_buf || 4 + cbor_len > sizeof(req))
		goto out;

	memcpy(req, &cmd, 4);
	memcpy(req + 4, cbor_buf, cbor_len);
	if (km_send(qsee_fd, bsg_fd, req, (uint32_t)(4 + cbor_len),
		    rsp, sizeof(rsp), &got_len) < 0 || got_len < 4)
		goto out;

	memcpy(&st, rsp, 4);
	if (st != 0) {
		fprintf(stderr, "GK_NEW_DELETE_USER failed: status=%d\n", st);
		goto out;
	}

	printf("DELETED uid=0x%08x\n", uid);
	rc = EXIT_OK;

out:
	free(cbor_buf);
	return rc;
}

static void usage(const char *argv0)
{
	fprintf(stderr,
		"Usage: %s <status|enroll|verify|delete-user> [--handle <path>] [--uid <id>] [-v]\n",
		argv0);
}

int main(int argc, char **argv)
{
	const char *subcmd;
	const char *handle_path = NULL;
	uint32_t uid = DEFAULT_LINUX_GK_UID;
	char bsg_path[PATH_MAX];
	int bsg_fd = -1;
	int qsee_fd = -1;
	int rc = EXIT_ERR;

	static const struct option opts[] = {
		{ "handle", required_argument, NULL, 'H' },
		{ "uid", required_argument, NULL, 'u' },
		{ "verbose", no_argument, NULL, 'v' },
		{ "help", no_argument, NULL, 'h' },
		{ NULL, 0, NULL, 0 }
	};

	harden_process();

	if (argc < 2) {
		usage(argv[0]);
		return EXIT_ERR;
	}

	subcmd = argv[1];
	optind = 2;
	for (;;) {
		int c = getopt_long(argc, argv, "H:u:vh", opts, NULL);
		if (c == -1)
			break;
		switch (c) {
		case 'H':
			handle_path = optarg;
			break;
		case 'u': {
			char *end = NULL;
			unsigned long val;
			errno = 0;
			val = strtoul(optarg, &end, 0);
			if (errno || !end || *end != '\0' || val == 0 || val > UINT32_MAX) {
				fprintf(stderr, "invalid --uid '%s' (must be 1..0xffffffff)\n",
					optarg);
				return EXIT_ERR;
			}
			uid = (uint32_t)val;
			break;
		}
		case 'v':
			g_verbose = true;
			break;
		case 'h':
			usage(argv[0]);
			return EXIT_OK;
		default:
			usage(argv[0]);
			return EXIT_ERR;
		}
	}

	if (optind < argc) {
		fprintf(stderr, "unexpected argument: %s\n", argv[optind]);
		return EXIT_ERR;
	}

	if (strcmp(subcmd, "status") != 0 &&
	    strcmp(subcmd, "enroll") != 0 &&
	    strcmp(subcmd, "verify") != 0 &&
	    strcmp(subcmd, "delete-user") != 0) {
		usage(argv[0]);
		return EXIT_ERR;
	}

	if ((strcmp(subcmd, "enroll") == 0 || strcmp(subcmd, "verify") == 0) &&
	    !handle_path) {
		fprintf(stderr, "%s requires --handle <path>\n", subcmd);
		return EXIT_ERR;
	}

	if (find_rpmb_bsg(bsg_path, sizeof(bsg_path)) < 0) {
		fprintf(stderr, "UFS RPMB BSG device not found: %s\n", strerror(errno));
		return EXIT_ERR;
	}

	bsg_fd = open(bsg_path, O_RDWR);
	if (bsg_fd < 0) {
		fprintf(stderr, "open %s failed: %s\n", bsg_path, strerror(errno));
		return EXIT_ERR;
	}
	rpmb_ufs_request_sense(bsg_fd);

	qsee_fd = open(DEV_QSEECOM_LITE, O_RDWR);
	if (qsee_fd < 0) {
		fprintf(stderr, "open %s failed: %s (is qseecom_lite loaded?)\n",
			DEV_QSEECOM_LITE, strerror(errno));
		close(bsg_fd);
		return EXIT_ERR;
	}

	if (strcmp(subcmd, "status") == 0)
		rc = cmd_status(qsee_fd, bsg_fd, bsg_path);
	else if (strcmp(subcmd, "enroll") == 0)
		rc = cmd_enroll(qsee_fd, bsg_fd, uid, handle_path);
	else if (strcmp(subcmd, "verify") == 0)
		rc = cmd_verify(qsee_fd, bsg_fd, uid, handle_path);
	else
		rc = cmd_delete_user(qsee_fd, bsg_fd, uid);

	close(qsee_fd);
	close(bsg_fd);
	return rc;
}
