/*
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Derive a 32-byte hardware-bound LUKS2 key on Qualcomm SM8475 by
 * mixing QTEE's CVMDeviceUniqueKey (UID 345 via /dev/tee0) with a user
 * passphrase read from stdin using HMAC-SHA256.
 * tested on lenovo y700 2nd gen, (asphalt / ROW)
 */

#include <errno.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <unistd.h>

#include <qcomtee_errno.h>
#include <qcomtee_object.h>
#include <qcomtee_object_types.h>

#define DEV_TEE "/dev/tee0"
#define DEFAULT_LABEL "asphalt-luks2-v1"
#define MAX_LABEL_LEN 128U
#define MAX_PASS_LEN 4096U
#define HW_KEY_LEN 32U

#define UBUF_INIT(u) ((struct qcomtee_ubuf){ (u), sizeof(*(u)) })

#define ICLIENTENV_OP_OPEN 0
#define ICLIENTENV_OP_REGISTER_AS_CLIENT 2
#define IVM_DEVICE_UNIQUE_KEY_OP_DERIVE 0
#define CVM_DEVICE_UNIQUE_KEY_UID 345U

struct supplicant {
	pthread_t thread;
	struct qcomtee_object *root;
};

#ifdef __GLIBC__
static int tee_call(int fd, unsigned long op, ...)
#else
static int tee_call(int fd, int op, ...)
#endif
{
	va_list ap;
	void *arg;
	int ret;

	va_start(ap, op);
	arg = va_arg(ap, void *);
	va_end(ap);

	pthread_setcanceltype(PTHREAD_CANCEL_ASYNCHRONOUS, NULL);
	ret = ioctl(fd, op, arg);
	pthread_setcanceltype(PTHREAD_CANCEL_DEFERRED, NULL);
	return ret;
}

static void *supplicant_worker(void *arg)
{
	struct supplicant *sup = (struct supplicant *)arg;

	while (1) {
		pthread_testcancel();
		if (qcomtee_object_process_one(sup->root))
			break;
	}
	return NULL;
}

static void supplicant_release(void *arg)
{
	struct supplicant *sup = (struct supplicant *)arg;

	if (sup->thread) {
		pthread_cancel(sup->thread);
		pthread_join(sup->thread, NULL);
	}
	free(sup);
}

/* Open /dev/tee0 root object and start the QTEE callback supplicant thread. */
static struct qcomtee_object *get_root(void)
{
	struct qcomtee_object *root;
	struct supplicant *sup;
	pthread_t thread;

	sup = calloc(1, sizeof(*sup));
	if (!sup)
		return QCOMTEE_OBJECT_NULL;

	root = qcomtee_object_root_init(DEV_TEE, tee_call, supplicant_release, sup);
	if (root == QCOMTEE_OBJECT_NULL) {
		free(sup);
		return QCOMTEE_OBJECT_NULL;
	}

	sup->root = root;
	if (pthread_create(&thread, NULL, supplicant_worker, sup)) {
		/* Releasing root invokes supplicant_release(), which frees sup. */
		qcomtee_object_refs_dec(root);
		return QCOMTEE_OBJECT_NULL;
	}

	sup->thread = thread;
	return root;
}

static struct qcomtee_object *get_client_env(struct qcomtee_object *root)
{
	struct qcomtee_object *creds_object;
	struct qcomtee_param params[2];
	qcomtee_result_t result = 0;
	int ret;

	if (qcomtee_object_credentials_init(root, &creds_object))
		return QCOMTEE_OBJECT_NULL;

	params[0].attr = QCOMTEE_OBJREF_INPUT;
	params[0].object = creds_object;
	params[1].attr = QCOMTEE_OBJREF_OUTPUT;
	params[1].object = QCOMTEE_OBJECT_NULL;

	ret = qcomtee_object_invoke(root, ICLIENTENV_OP_REGISTER_AS_CLIENT,
				    params, 2, &result);
	if (ret || result != QCOMTEE_OK) {
		if (ret)
			qcomtee_object_refs_dec(creds_object);
		return QCOMTEE_OBJECT_NULL;
	}

	return params[1].object;
}

/* Query QTEE CVMDeviceUniqueKey (UID 345) for the 32-byte SoC-bound key. */
static int derive_hw_key(uint8_t hw_key[HW_KEY_LEN])
{
	struct qcomtee_object *root = QCOMTEE_OBJECT_NULL;
	struct qcomtee_object *client_env = QCOMTEE_OBJECT_NULL;
	struct qcomtee_object *duk = QCOMTEE_OBJECT_NULL;
	struct qcomtee_param params[2];
	uint32_t uid = CVM_DEVICE_UNIQUE_KEY_UID;
	qcomtee_result_t result = 0;
	int rc = -1;

	root = get_root();
	if (root == QCOMTEE_OBJECT_NULL) {
		fprintf(stderr, "qtee-luks-key: failed to open %s\n", DEV_TEE);
		return -1;
	}

	client_env = get_client_env(root);
	if (client_env == QCOMTEE_OBJECT_NULL) {
		fprintf(stderr, "qtee-luks-key: failed to obtain IClientEnv\n");
		goto out;
	}

	params[0].attr = QCOMTEE_UBUF_INPUT;
	params[0].ubuf = UBUF_INIT(&uid);
	params[1].attr = QCOMTEE_OBJREF_OUTPUT;
	params[1].object = QCOMTEE_OBJECT_NULL;
	if (qcomtee_object_invoke(client_env, ICLIENTENV_OP_OPEN, params, 2, &result) ||
	    result != QCOMTEE_OK || params[1].object == QCOMTEE_OBJECT_NULL) {
		fprintf(stderr, "qtee-luks-key: failed to open CVMDeviceUniqueKey (%d)\n",
			result);
		goto out;
	}
	duk = params[1].object;

	params[0].attr = QCOMTEE_UBUF_OUTPUT;
	params[0].ubuf.addr = hw_key;
	params[0].ubuf.size = HW_KEY_LEN;
	if (qcomtee_object_invoke(duk, IVM_DEVICE_UNIQUE_KEY_OP_DERIVE,
				  params, 1, &result) ||
	    result != QCOMTEE_OK || params[0].ubuf.size != HW_KEY_LEN) {
		fprintf(stderr,
			"qtee-luks-key: IVMDeviceUniqueKey_derive failed (%d, len=%zu)\n",
			result, params[0].ubuf.size);
		goto out;
	}

	rc = 0;
out:
	if (duk != QCOMTEE_OBJECT_NULL)
		qcomtee_object_refs_dec(duk);
	if (client_env != QCOMTEE_OBJECT_NULL)
		qcomtee_object_refs_dec(client_env);
	if (root != QCOMTEE_OBJECT_NULL)
		qcomtee_object_refs_dec(root);
	return rc;
}

/* Read passphrase from stdin, strip one trailing LF/CRLF, and reject > max_pass bytes. */
static ssize_t read_passphrase(uint8_t *buf, size_t max_pass, size_t cap)
{
	size_t len = 0;

	while (len < cap) {
		ssize_t n = read(STDIN_FILENO, buf + len, cap - len);

		if (n < 0) {
			if (errno == EINTR)
				continue;
			fprintf(stderr, "qtee-luks-key: stdin read failed: %s\n",
				strerror(errno));
			return -1;
		}
		if (n == 0)
			break;
		len += (size_t)n;
	}

	if (len > 0 && buf[len - 1] == '\n') {
		len--;
		if (len > 0 && buf[len - 1] == '\r')
			len--;
	}

	if (len == 0) {
		fprintf(stderr, "qtee-luks-key: empty passphrase on stdin\n");
		return -1;
	}

	if (len > max_pass) {
		fprintf(stderr, "qtee-luks-key: passphrase exceeds %zu bytes\n",
			max_pass);
		return -1;
	}

	return (ssize_t)len;
}

static void print_usage(FILE *stream)
{
	fprintf(stream,
		"Usage: qtee-luks-key [--label <str>] [-h|--help]\n"
		"\n"
		"Reads a passphrase from stdin, derives a 32-byte hardware secret\n"
		"from QTEE CVMDeviceUniqueKey (%s), and outputs 32 raw bytes of\n"
		"HMAC-SHA256(hw_key, label || '\\0' || passphrase) to stdout.\n"
		"\n"
		"Options:\n"
		"  --label <str>  Domain separation label (default: %s, max %u bytes)\n"
		"  -h, --help     Show this help message\n",
		DEV_TEE, DEFAULT_LABEL, MAX_LABEL_LEN);
}

int main(int argc, char **argv)
{
	const char *label = DEFAULT_LABEL;
	const struct rlimit no_core = { 0, 0 };
	struct {
		uint8_t hw_key[HW_KEY_LEN];
		uint8_t msg[MAX_LABEL_LEN + 1U + MAX_PASS_LEN + 3U];
		uint8_t out_key[HW_KEY_LEN];
	} sec;
	size_t label_len;
	ssize_t pass_len;
	size_t out_len = 0;
	int locked;
	int exit_code = 1;

	/* Block core dumps and non-root ptrace before touching any secrets. */
	(void)prctl(PR_SET_DUMPABLE, 0);
	(void)setrlimit(RLIMIT_CORE, &no_core);

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
			print_usage(stdout);
			return 0;
		}
		if (strcmp(argv[i], "--label") == 0) {
			if (i + 1 >= argc) {
				fprintf(stderr, "qtee-luks-key: --label requires an argument\n");
				return 1;
			}
			label = argv[++i];
			continue;
		}
		fprintf(stderr, "qtee-luks-key: unknown option: %s\n", argv[i]);
		print_usage(stderr);
		return 1;
	}

	label_len = strlen(label);
	if (label_len == 0 || label_len > MAX_LABEL_LEN) {
		fprintf(stderr, "qtee-luks-key: label must be 1..%u bytes\n", MAX_LABEL_LEN);
		return 1;
	}

	memset(&sec, 0, sizeof(sec));
	locked = (mlock(&sec, sizeof(sec)) == 0);

	memcpy(sec.msg, label, label_len);
	sec.msg[label_len] = '\0';

	pass_len = read_passphrase(sec.msg + label_len + 1U, MAX_PASS_LEN,
				   MAX_PASS_LEN + 3U);
	if (pass_len < 0)
		goto cleanse;

	if (derive_hw_key(sec.hw_key) != 0)
		goto cleanse;

	if (!EVP_Q_mac(NULL, "HMAC", NULL, "SHA256", NULL,
		       sec.hw_key, sizeof(sec.hw_key),
		       sec.msg, label_len + 1U + (size_t)pass_len,
		       sec.out_key, sizeof(sec.out_key), &out_len) ||
	    out_len != sizeof(sec.out_key)) {
		fprintf(stderr, "qtee-luks-key: EVP_Q_mac(HMAC-SHA256) failed\n");
		goto cleanse;
	}

	if (fwrite(sec.out_key, 1, sizeof(sec.out_key), stdout) != sizeof(sec.out_key) ||
	    fflush(stdout) != 0) {
		fprintf(stderr, "qtee-luks-key: stdout write failed\n");
		goto cleanse;
	}

	exit_code = 0;

cleanse:
	OPENSSL_cleanse(&sec, sizeof(sec));
	if (locked)
		munlock(&sec, sizeof(sec));
	return exit_code;
}
