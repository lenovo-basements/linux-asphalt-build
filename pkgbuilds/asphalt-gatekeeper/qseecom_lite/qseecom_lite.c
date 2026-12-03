// SPDX-License-Identifier: GPL-2.0-only
/*
 * Minimal synchronous QSEECom + legacy TZ_SVC_LISTENER relay (/dev/qseecom_lite)
 * for communicating with preloaded keymaster64 (Gatekeeper) on Qualcomm SM8475.
 */

#define pr_fmt(fmt) "qseecom_lite: " fmt

#include <linux/arm-smccc.h>
#include <linux/capability.h>
#include <linux/delay.h>
#include <linux/errno.h>
#include <linux/firmware/qcom/qcom_scm.h>
#include <linux/firmware/qcom/qcom_tzmem.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/ioctl.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/sizes.h>
#include <linux/string.h>
#include <linux/types.h>
#include <linux/uaccess.h>

#define LEGACY_SCM_INTERRUPTED		1UL
#define LEGACY_SCM_V2_EBUSY		(-12L)
#define LEGACY_SCM_EBUSY_WAIT_MS	30
#define LEGACY_SCM_EBUSY_MAX_RETRY	20

#define QSEECOM_OWNER_TZ_APPS		48
#define QSEECOM_OWNER_QSEE_OS		50

#define QSEECOM_SVC_APP_ID_PLACEHOLDER	0
#define QSEECOM_CMD_APP_SEND		1

#define TZ_SVC_LISTENER			2
#define TZ_CMD_LISTENER_REG		1
#define TZ_CMD_LISTENER_DEREG		2
#define TZ_CMD_LISTENER_RESP		3

#define LISTENER_ID_RPMB		0x2000U
#define LISTENER_ID_FILE		0x000aU

#define RPMB_BUF_SIZE			(28U * SZ_1K)
#define FILE_BUF_SIZE			(20U * SZ_1K)
#define CMD_BUF_SIZE			SZ_8K
#define CMD_REQ_MAX			2048U
#define CMD_RSP_OFF			2048U
#define CMD_RSP_MAX			4096U
#define CMD_EXT_OFF			6144U

#define QSEECOM_RESULT_SUCCESS		0UL
#define QSEECOM_RESULT_INCOMPLETE	1UL

struct qseecom_lite_step {
	__u32 op;         /* 0 = APP_SEND, 1 = LISTENER_RESP */
	__u32 id;         /* app_id (op=0, or 0 -> keymaster64) or listener_id (op=1) */
	__s32 status;     /* listener status (op=1: 0 or -1) */
	__u32 req_len;    /* bytes in req_ptr */
	__u32 rsp_len;    /* max bytes for cmd rsp (op=0) */
	__u32 result;     /* OUT: res.a1 (0=SUCCESS, 1=INCOMPLETE) */
	__u32 resp_type;  /* OUT: res.a2 */
	__u32 cb_lid;     /* OUT: res.a3 */
	__s64 scm_ret;    /* OUT: (s64)res.a0 */
	__u64 req_ptr;    /* userspace ptr: cmd req (op=0) or listener shm reply (op=1) */
	__u64 rsp_ptr;    /* userspace ptr: cmd rsp (result==0) or listener shm req (result==1) */
	__u32 cb_buf_max; /* max bytes to copy to rsp_ptr */
	__u32 cb_buf_len; /* OUT: bytes copied to rsp_ptr */
};

#define QSEECOM_LITE_IOCTL_STEP		_IOWR('Q', 1, struct qseecom_lite_step)

static DEFINE_MUTEX(qseecom_lock);
static struct qcom_tzmem_pool *g_pool;
static u8 *g_rpmb_buf;
static u8 *g_file_buf;
static u8 *g_cmd_buf;
static bool g_rpmb_reg;
static bool g_file_reg;
static bool g_misc_reg;
static u32 g_km_app_id;
static u32 g_saved_rsp_len;

static void raw_qseecom_smc(u32 owner, u32 svc, u32 cmd, u64 arginfo,
			    u64 x2, u64 x3, u64 x4, u64 x5,
			    struct arm_smccc_res *res)
{
	u32 base_a0 = ARM_SMCCC_CALL_VAL(ARM_SMCCC_STD_CALL,
					 ARM_SMCCC_SMC_64,
					 owner, (svc << 8) | cmd);
	int retry = 0;

	do {
		unsigned long a0 = base_a0;
		struct arm_smccc_quirk quirk = { .id = ARM_SMCCC_QUIRK_QCOM_A6 };

		quirk.state.a6 = 0;
		do {
			arm_smccc_smc_quirk(a0, arginfo, x2, x3, x4, x5,
					    quirk.state.a6, 0, res, &quirk);
			if (res->a0 == LEGACY_SCM_INTERRUPTED)
				a0 = res->a0;
		} while (res->a0 == LEGACY_SCM_INTERRUPTED);

		if ((long)res->a0 == LEGACY_SCM_V2_EBUSY) {
			if (retry++ >= LEGACY_SCM_EBUSY_MAX_RETRY)
				break;
			msleep(LEGACY_SCM_EBUSY_WAIT_MS);
		}
	} while ((long)res->a0 == LEGACY_SCM_V2_EBUSY);
}

static int qseecom_lite_open(struct inode *inode, struct file *file)
{
	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	return 0;
}

static long qseecom_lite_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct qseecom_lite_step step;
	struct arm_smccc_res res = { 0 };
	void __user *argp = (void __user *)arg;
	u8 *req = g_cmd_buf;
	u8 *rsp = g_cmd_buf + CMD_RSP_OFF;
	__le64 *ext_args = (__le64 *)(g_cmd_buf + CMD_EXT_OFF);
	long err = 0;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;

	if (cmd != QSEECOM_LITE_IOCTL_STEP)
		return -ENOTTY;

	if (copy_from_user(&step, argp, sizeof(step)))
		return -EFAULT;

	mutex_lock(&qseecom_lock);

	if (step.op == 0) {
		u32 app_id = step.id ? step.id : g_km_app_id;

		if (step.req_len == 0 || step.req_len > CMD_REQ_MAX ||
		    step.rsp_len == 0 || step.rsp_len > CMD_RSP_MAX ||
		    !step.req_ptr) {
			err = -EINVAL;
			goto out_scrub;
		}

		memzero_explicit(g_cmd_buf, CMD_BUF_SIZE);
		if (copy_from_user(req, (const void __user *)(uintptr_t)step.req_ptr,
				   step.req_len)) {
			err = -EFAULT;
			goto out_scrub;
		}

		g_saved_rsp_len = step.rsp_len;
		ext_args[0] = cpu_to_le64(qcom_tzmem_to_phys(rsp));
		ext_args[1] = cpu_to_le64(step.rsp_len);

		raw_qseecom_smc(QSEECOM_OWNER_TZ_APPS,
				QSEECOM_SVC_APP_ID_PLACEHOLDER,
				QSEECOM_CMD_APP_SEND,
				0x885,
				app_id,
				qcom_tzmem_to_phys(req),
				step.req_len,
				qcom_tzmem_to_phys(ext_args),
				&res);
	} else if (step.op == 1) {
		if (step.id == LISTENER_ID_RPMB) {
			if (step.req_len > RPMB_BUF_SIZE) {
				err = -EINVAL;
				goto out_scrub;
			}
			if (step.req_len > 0 &&
			    (!step.req_ptr ||
			     copy_from_user(g_rpmb_buf,
					    (const void __user *)(uintptr_t)step.req_ptr,
					    step.req_len))) {
				err = step.req_ptr ? -EFAULT : -EINVAL;
				goto out_scrub;
			}
		} else if (step.id == LISTENER_ID_FILE) {
			if (step.req_len > FILE_BUF_SIZE) {
				err = -EINVAL;
				goto out_scrub;
			}
			if (step.req_len > 0 &&
			    (!step.req_ptr ||
			     copy_from_user(g_file_buf,
					    (const void __user *)(uintptr_t)step.req_ptr,
					    step.req_len))) {
				err = step.req_ptr ? -EFAULT : -EINVAL;
				goto out_scrub;
			}
		} else {
			err = -EINVAL;
			goto out_scrub;
		}

		raw_qseecom_smc(QSEECOM_OWNER_QSEE_OS,
				TZ_SVC_LISTENER,
				TZ_CMD_LISTENER_RESP,
				0x02,
				step.id,
				(u64)(s64)step.status,
				0, 0, &res);
	} else {
		err = -EINVAL;
		goto out_scrub;
	}

	step.scm_ret = (s64)res.a0;
	step.result = (u32)res.a1;
	step.resp_type = (u32)res.a2;
	step.cb_lid = (u32)res.a3;
	step.cb_buf_len = 0;

	if (res.a0 == 0 && res.a1 == QSEECOM_RESULT_INCOMPLETE) {
		const u8 *src = NULL;
		u32 src_len = 0;

		if (step.cb_lid == LISTENER_ID_RPMB) {
			src = g_rpmb_buf;
			src_len = RPMB_BUF_SIZE;
		} else if (step.cb_lid == LISTENER_ID_FILE) {
			src = g_file_buf;
			src_len = FILE_BUF_SIZE;
		}

		if (src && step.rsp_ptr && step.cb_buf_max > 0) {
			u32 to_copy = min(src_len, step.cb_buf_max);

			if (copy_to_user((void __user *)(uintptr_t)step.rsp_ptr,
					 src, to_copy)) {
				err = -EFAULT;
				goto out_scrub;
			}
			step.cb_buf_len = to_copy;
		}

		if (copy_to_user(argp, &step, sizeof(step))) {
			err = -EFAULT;
			goto out_scrub;
		}
		mutex_unlock(&qseecom_lock);
		return 0;
	}

	if (res.a0 == 0 && res.a1 == QSEECOM_RESULT_SUCCESS &&
	    step.rsp_ptr && step.cb_buf_max > 0 && g_saved_rsp_len > 0) {
		u32 to_copy = min_t(u32, g_saved_rsp_len, step.cb_buf_max);

		to_copy = min_t(u32, to_copy, CMD_RSP_MAX);
		if (copy_to_user((void __user *)(uintptr_t)step.rsp_ptr,
				 rsp, to_copy)) {
			err = -EFAULT;
			goto out_scrub;
		}
		step.cb_buf_len = to_copy;
	}

	if (copy_to_user(argp, &step, sizeof(step)))
		err = -EFAULT;

out_scrub:
	/* Do not leave plaintext PIN/response bytes sitting in shared TZ memory. */
	memzero_explicit(g_cmd_buf, CMD_BUF_SIZE);
	g_saved_rsp_len = 0;
	mutex_unlock(&qseecom_lock);
	return err;
}

static const struct file_operations qseecom_lite_fops = {
	.owner = THIS_MODULE,
	.open = qseecom_lite_open,
	.unlocked_ioctl = qseecom_lite_ioctl,
};

static struct miscdevice qseecom_lite_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "qseecom_lite",
	.fops = &qseecom_lite_fops,
	.mode = 0600,
};

static void cleanup_resources(void)
{
	struct arm_smccc_res res = { 0 };

	if (g_misc_reg) {
		misc_deregister(&qseecom_lite_misc);
		g_misc_reg = false;
	}
	if (g_rpmb_reg) {
		raw_qseecom_smc(QSEECOM_OWNER_QSEE_OS, TZ_SVC_LISTENER,
				TZ_CMD_LISTENER_DEREG, 0x01,
				LISTENER_ID_RPMB, 0, 0, 0, &res);
		g_rpmb_reg = false;
	}
	if (g_file_reg) {
		raw_qseecom_smc(QSEECOM_OWNER_QSEE_OS, TZ_SVC_LISTENER,
				TZ_CMD_LISTENER_DEREG, 0x01,
				LISTENER_ID_FILE, 0, 0, 0, &res);
		g_file_reg = false;
	}
	if (g_cmd_buf) {
		memzero_explicit(g_cmd_buf, CMD_BUF_SIZE);
		qcom_tzmem_free(g_cmd_buf);
		g_cmd_buf = NULL;
	}
	if (g_file_buf) {
		memzero_explicit(g_file_buf, FILE_BUF_SIZE);
		qcom_tzmem_free(g_file_buf);
		g_file_buf = NULL;
	}
	if (g_rpmb_buf) {
		memzero_explicit(g_rpmb_buf, RPMB_BUF_SIZE);
		qcom_tzmem_free(g_rpmb_buf);
		g_rpmb_buf = NULL;
	}
	if (g_pool) {
		qcom_tzmem_pool_free(g_pool);
		g_pool = NULL;
	}
}

static int __init qseecom_lite_init(void)
{
	struct qcom_tzmem_pool_config pool_config = {
		.initial_size = SZ_64K,
		.policy = QCOM_TZMEM_POLICY_MULTIPLIER,
		.increment = 2,
		.max_size = SZ_128K,
	};
	struct arm_smccc_res res = { 0 };
	int ret;

	ret = qcom_scm_qseecom_app_get_id("keymaster64", &g_km_app_id);
	if (ret) {
		pr_err("app_get_id(keymaster64) failed: %d\n", ret);
		return ret;
	}

	g_pool = qcom_tzmem_pool_new(&pool_config);
	if (IS_ERR(g_pool)) {
		ret = PTR_ERR(g_pool);
		g_pool = NULL;
		return ret;
	}

	g_rpmb_buf = qcom_tzmem_alloc(g_pool, RPMB_BUF_SIZE, GFP_KERNEL);
	g_file_buf = qcom_tzmem_alloc(g_pool, FILE_BUF_SIZE, GFP_KERNEL);
	g_cmd_buf = qcom_tzmem_alloc(g_pool, CMD_BUF_SIZE, GFP_KERNEL);
	if (!g_rpmb_buf || !g_file_buf || !g_cmd_buf) {
		ret = -ENOMEM;
		goto err_cleanup;
	}

	memset(g_rpmb_buf, 0, RPMB_BUF_SIZE);
	memset(g_file_buf, 0, FILE_BUF_SIZE);
	memset(g_cmd_buf, 0, CMD_BUF_SIZE);

	raw_qseecom_smc(QSEECOM_OWNER_QSEE_OS, TZ_SVC_LISTENER,
			TZ_CMD_LISTENER_REG, 0x83,
			LISTENER_ID_RPMB, qcom_tzmem_to_phys(g_rpmb_buf),
			RPMB_BUF_SIZE, 0, &res);
	if (res.a0 || res.a1) {
		pr_err("register RPMB listener failed: a0=%ld a1=%lu\n",
		       (long)res.a0, res.a1);
		ret = -EIO;
		goto err_cleanup;
	}
	g_rpmb_reg = true;

	raw_qseecom_smc(QSEECOM_OWNER_QSEE_OS, TZ_SVC_LISTENER,
			TZ_CMD_LISTENER_REG, 0x83,
			LISTENER_ID_FILE, qcom_tzmem_to_phys(g_file_buf),
			FILE_BUF_SIZE, 0, &res);
	if (res.a0 || res.a1) {
		pr_err("register FILE listener failed: a0=%ld a1=%lu\n",
		       (long)res.a0, res.a1);
		ret = -EIO;
		goto err_cleanup;
	}
	g_file_reg = true;

	ret = misc_register(&qseecom_lite_misc);
	if (ret) {
		pr_err("misc_register failed: %d\n", ret);
		goto err_cleanup;
	}
	g_misc_reg = true;
	pr_info("registered /dev/qseecom_lite (keymaster64 app_id=%u)\n", g_km_app_id);
	return 0;

err_cleanup:
	cleanup_resources();
	return ret;
}

static void __exit qseecom_lite_exit(void)
{
	cleanup_resources();
	pr_info("unloaded cleanly\n");
}

module_init(qseecom_lite_init);
module_exit(qseecom_lite_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Minimal /dev/qseecom_lite relay for Qualcomm keymaster64 Gatekeeper");
