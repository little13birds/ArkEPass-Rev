// SPDX-License-Identifier: GPL-2.0-only
/*
 * Virtual 6-axis IMU driver for Passport QEMU simulator.
 * Exposes /sys/bus/iio/devices/iio:deviceN matching "lsm6ds3tr-c_accel" and
 * "lsm6ds3tr-c_gyro", plus atomic "passport_motion_raw" read by sensor.c.
 *
 * Angle-conserving gyro accumulator:
 *   Host writes {ax, ay, az, gx, gy, gz, dt_us} (16 B) or legacy 12 B packets.
 *   Rather than overwriting rapid gyro pulses between guest polls (which forces
 *   attitude.c's 2.2 rad/s gravity term to crawl for 1-2 s after stopping), we
 *   accumulate exact (g * dt_us) in s64 and emit the exact average angular rate
 *   over the guest read interval, carrying over any remainder or s16 clamping.
 */
#include <linux/fs.h>
#include <linux/iio/iio.h>
#include <linux/ktime.h>
#include <linux/math64.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>

struct sim_imu_pkt_v1 {
	s16 ax, ay, az;
	s16 gx, gy, gz;
} __packed;

struct sim_imu_pkt {
	s16 ax, ay, az;
	s16 gx, gy, gz;
	u32 dt_us;
} __packed;

static DEFINE_SPINLOCK(g_lock);
static struct sim_imu_pkt_v1 g_sample = {0, 0, 16393, 0, 0, 0}; /* +1g on Z */
static s64 g_acc_gx, g_acc_gy, g_acc_gz; /* LSB * us */
static s64 g_last_read_ns;
static bool g_has_acc;

static s16 pop_avg_gyro(s64 *acc, s64 dt_us)
{
	s64 avg;
	if (dt_us <= 0)
		return 0;
	avg = div64_s64(*acc, dt_us);
	if (avg > 32767)
		avg = 32767;
	else if (avg < -32768)
		avg = -32768;
	*acc -= avg * dt_us;
	return (s16)avg;
}

static ssize_t passport_motion_raw_show(struct device *dev,
					struct device_attribute *attr, char *buf)
{
	struct sim_imu_pkt_v1 s;
	unsigned long flags;
	s64 now_ns = ktime_get_ns();

	spin_lock_irqsave(&g_lock, flags);
	s = g_sample;
	if (g_has_acc) {
		s64 dt_us = 16000;
		if (g_last_read_ns > 0 && now_ns > g_last_read_ns) {
			s64 elapsed_us = div64_s64(now_ns - g_last_read_ns, 1000);
			if (elapsed_us > 500000) {
				/* Guest was idle >500ms (e.g. just opened app): drop stale history */
				g_acc_gx = g_acc_gy = g_acc_gz = 0;
				dt_us = 16000;
			} else {
				dt_us = clamp_t(s64, elapsed_us, 1000, 120000);
			}
		}
		s.gx = pop_avg_gyro(&g_acc_gx, dt_us);
		s.gy = pop_avg_gyro(&g_acc_gy, dt_us);
		s.gz = pop_avg_gyro(&g_acc_gz, dt_us);
		g_last_read_ns = now_ns;
	}
	spin_unlock_irqrestore(&g_lock, flags);

	return scnprintf(buf, PAGE_SIZE, "%d %d %d %d %d %d\n",
			 s.ax, s.ay, s.az, s.gx, s.gy, s.gz);
}

static DEVICE_ATTR_RO(passport_motion_raw);

static struct attribute *accel_extra_attrs[] = {
	&dev_attr_passport_motion_raw.attr,
	NULL,
};

static const struct attribute_group accel_attr_group = {
	.attrs = accel_extra_attrs,
};

static int sim_imu_read_raw(struct iio_dev *indio, struct iio_chan_spec const *ch,
			    int *val, int *val2, long mask)
{
	struct sim_imu_pkt_v1 s;
	unsigned long flags;

	if (mask == IIO_CHAN_INFO_SCALE) {
		if (ch->type == IIO_ACCEL) {
			*val = 0;
			*val2 = 598; /* ~0.000598 m/s^2 per LSB (±2g) */
		} else {
			*val = 0;
			*val2 = 1222; /* ~0.001222 rad/s per LSB (±2000dps) */
		}
		return IIO_VAL_INT_PLUS_MICRO;
	}
	if (mask == IIO_CHAN_INFO_SAMP_FREQ) {
		*val = 416;
		return IIO_VAL_INT;
	}
	if (mask != IIO_CHAN_INFO_RAW)
		return -EINVAL;

	spin_lock_irqsave(&g_lock, flags);
	s = g_sample;
	spin_unlock_irqrestore(&g_lock, flags);

	if (ch->type == IIO_ACCEL) {
		if (ch->channel2 == IIO_MOD_X) *val = s.ax;
		else if (ch->channel2 == IIO_MOD_Y) *val = s.ay;
		else *val = s.az;
	} else {
		if (ch->channel2 == IIO_MOD_X) *val = s.gx;
		else if (ch->channel2 == IIO_MOD_Y) *val = s.gy;
		else *val = s.gz;
	}
	return IIO_VAL_INT;
}

static int sim_imu_write_raw(struct iio_dev *indio, struct iio_chan_spec const *ch,
			     int val, int val2, long mask)
{
	(void)indio; (void)ch; (void)val; (void)val2; (void)mask;
	return 0;
}

static const struct iio_chan_spec accel_chans[] = {
	{ .type = IIO_ACCEL, .modified = 1, .channel2 = IIO_MOD_X,
	  .info_mask_separate = BIT(IIO_CHAN_INFO_RAW),
	  .info_mask_shared_by_type = BIT(IIO_CHAN_INFO_SCALE) | BIT(IIO_CHAN_INFO_SAMP_FREQ) },
	{ .type = IIO_ACCEL, .modified = 1, .channel2 = IIO_MOD_Y,
	  .info_mask_separate = BIT(IIO_CHAN_INFO_RAW),
	  .info_mask_shared_by_type = BIT(IIO_CHAN_INFO_SCALE) | BIT(IIO_CHAN_INFO_SAMP_FREQ) },
	{ .type = IIO_ACCEL, .modified = 1, .channel2 = IIO_MOD_Z,
	  .info_mask_separate = BIT(IIO_CHAN_INFO_RAW),
	  .info_mask_shared_by_type = BIT(IIO_CHAN_INFO_SCALE) | BIT(IIO_CHAN_INFO_SAMP_FREQ) },
};

static const struct iio_chan_spec gyro_chans[] = {
	{ .type = IIO_ANGL_VEL, .modified = 1, .channel2 = IIO_MOD_X,
	  .info_mask_separate = BIT(IIO_CHAN_INFO_RAW),
	  .info_mask_shared_by_type = BIT(IIO_CHAN_INFO_SCALE) | BIT(IIO_CHAN_INFO_SAMP_FREQ) },
	{ .type = IIO_ANGL_VEL, .modified = 1, .channel2 = IIO_MOD_Y,
	  .info_mask_separate = BIT(IIO_CHAN_INFO_RAW),
	  .info_mask_shared_by_type = BIT(IIO_CHAN_INFO_SCALE) | BIT(IIO_CHAN_INFO_SAMP_FREQ) },
	{ .type = IIO_ANGL_VEL, .modified = 1, .channel2 = IIO_MOD_Z,
	  .info_mask_separate = BIT(IIO_CHAN_INFO_RAW),
	  .info_mask_shared_by_type = BIT(IIO_CHAN_INFO_SCALE) | BIT(IIO_CHAN_INFO_SAMP_FREQ) },
};

static const struct iio_info accel_info = {
	.read_raw = sim_imu_read_raw,
	.write_raw = sim_imu_write_raw,
	.attrs = &accel_attr_group,
};

static const struct iio_info gyro_info = {
	.read_raw = sim_imu_read_raw,
	.write_raw = sim_imu_write_raw,
};

static ssize_t sim_imu_write(struct file *f, const char __user *buf, size_t count, loff_t *ppos)
{
	unsigned long flags;
	(void)f; (void)ppos;

	if (count >= sizeof(struct sim_imu_pkt)) {
		struct sim_imu_pkt p;
		s64 dt_us;
		if (copy_from_user(&p, buf, sizeof(p)))
			return -EFAULT;
		dt_us = clamp_t(s64, (s64)p.dt_us, 1000, 100000);
		spin_lock_irqsave(&g_lock, flags);
		g_sample.ax = p.ax; g_sample.ay = p.ay; g_sample.az = p.az;
		g_sample.gx = p.gx; g_sample.gy = p.gy; g_sample.gz = p.gz;
		g_acc_gx = clamp_t(s64, g_acc_gx + (s64)p.gx * dt_us, -32767LL * 200000, 32767LL * 200000);
		g_acc_gy = clamp_t(s64, g_acc_gy + (s64)p.gy * dt_us, -32767LL * 200000, 32767LL * 200000);
		g_acc_gz = clamp_t(s64, g_acc_gz + (s64)p.gz * dt_us, -32767LL * 200000, 32767LL * 200000);
		g_has_acc = true;
		spin_unlock_irqrestore(&g_lock, flags);
		return sizeof(p);
	}

	if (count >= sizeof(struct sim_imu_pkt_v1)) {
		struct sim_imu_pkt_v1 s;
		if (copy_from_user(&s, buf, sizeof(s)))
			return -EFAULT;
		spin_lock_irqsave(&g_lock, flags);
		g_sample = s;
		g_has_acc = false;
		spin_unlock_irqrestore(&g_lock, flags);
		return sizeof(s);
	}
	return -EINVAL;
}

static const struct file_operations sim_imu_fops = {
	.owner = THIS_MODULE,
	.write = sim_imu_write,
};

static struct miscdevice sim_imu_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "passport_sim_imu",
	.fops = &sim_imu_fops,
};

static struct platform_device *g_pdev;
static struct iio_dev *g_accel, *g_gyro;

static int __init sim_imu_init(void)
{
	int ret;
	g_pdev = platform_device_register_simple("passport-sim-imu", -1, NULL, 0);
	if (IS_ERR(g_pdev))
		return PTR_ERR(g_pdev);

	g_accel = devm_iio_device_alloc(&g_pdev->dev, 0);
	g_gyro  = devm_iio_device_alloc(&g_pdev->dev, 0);
	if (!g_accel || !g_gyro)
		return -ENOMEM;

	g_accel->name = "lsm6ds3tr-c_accel";
	g_accel->info = &accel_info;
	g_accel->channels = accel_chans;
	g_accel->num_channels = ARRAY_SIZE(accel_chans);
	g_accel->modes = INDIO_DIRECT_MODE;
	ret = devm_iio_device_register(&g_pdev->dev, g_accel);
	if (ret) return ret;

	g_gyro->name = "lsm6ds3tr-c_gyro";
	g_gyro->info = &gyro_info;
	g_gyro->channels = gyro_chans;
	g_gyro->num_channels = ARRAY_SIZE(gyro_chans);
	g_gyro->modes = INDIO_DIRECT_MODE;
	ret = devm_iio_device_register(&g_pdev->dev, g_gyro);
	if (ret) return ret;

	ret = misc_register(&sim_imu_misc);
	pr_info("passport-sim-imu: registered lsm6ds3tr-c_{accel,gyro} (angle-conserving)\n");
	return ret;
}

static void __exit sim_imu_exit(void)
{
	misc_deregister(&sim_imu_misc);
	platform_device_unregister(g_pdev);
}

module_init(sim_imu_init);
module_exit(sim_imu_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Passport QEMU virtual LSM6DS3TR-C IMU (angle-conserving)");
