// SPDX-License-Identifier: GPL-2.0-only
/*
 * Full-duplex virtual ALSA sound card driver for Passport QEMU simulator.
 * Registers card "Passport-TAC5242" matching real hardware capabilities:
 *   - Playback (1..2ch, 8k..192k Hz, S16_LE / S24_LE / S32_LE) -> /dev/passport_sim_audio read()
 *   - Capture  (1..2ch, 8k..192k Hz, S16_LE / S24_LE / S32_LE) <- /dev/passport_sim_audio write()
 *   - ALSA mixer controls ("Master Playback Volume", "Capture Volume")
 *   - Control event stream (/dev/passport_sim_audio_ctl) with exact bits sync
 */
#include <linux/fs.h>
#include <linux/hrtimer.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include <linux/wait.h>

#include <sound/control.h>
#include <sound/core.h>
#include <sound/initval.h>
#include <sound/pcm.h>
#include <sound/pcm_params.h>

#define SIM_AUD_RING_BYTES (1024 * 1024)
#define SIM_AUD_DMA_BYTES  (512 * 1024)
#define SIM_AUD_IO_CHUNK   (32 * 1024)
#define SIM_AUD_TICK_NS    10000000LL /* 10 ms period pacing */
#define SIM_CTL_QUEUE_CAP  32

struct sim_aud_ctl_evt {
	u32 type; /* 1=pb_fmt(rate,ch,bits), 2=cap_ctl(active,rate,ch,bits), 3=vol(pct,0,0,0) */
	u32 a;
	u32 b;
	u32 c;
	u32 d;
};

struct sim_audio_dev {
	struct snd_card *card;
	struct snd_pcm *pcm;
	struct snd_pcm_substream *pb_sub;
	struct snd_pcm_substream *cap_sub;
	struct hrtimer pb_timer;
	struct hrtimer cap_timer;
	spinlock_t lock;
	wait_queue_head_t read_wait;
	wait_queue_head_t ctl_wait;

	/* Playback ring (ALSA -> agent -> host) */
	u8 *pb_ring;
	u8 *read_tmp;
	size_t pb_rpos, pb_wpos, pb_count;

	/* Capture ring (host -> agent -> ALSA) */
	u8 *cap_ring;
	u8 *write_tmp;
	size_t cap_rpos, cap_wpos, cap_count;

	/* Control event ring */
	struct sim_aud_ctl_evt ctl_q[SIM_CTL_QUEUE_CAP];
	size_t ctl_rpos, ctl_wpos, ctl_count;

	/* Playback DMA state */
	u8 *pb_dma;
	size_t pb_pos_bytes, pb_period_bytes, pb_buf_bytes, pb_period_acc;
	snd_pcm_uframes_t pb_consumed_frames;
	u32 pb_rate, pb_ch, pb_bits, pb_frame_bytes, pb_frame_rem;
	bool pb_running;

	/* Capture DMA state */
	u8 *cap_dma;
	size_t cap_pos_bytes, cap_period_bytes, cap_buf_bytes, cap_period_acc;
	u32 cap_rate, cap_ch, cap_bits, cap_frame_bytes, cap_frame_rem;
	bool cap_running;

	/* Mixer volumes (0..100) */
	int pb_vol;
	int cap_vol;
};

static struct sim_audio_dev *g_aud;
static struct platform_device *g_pdev;

static const struct snd_pcm_hardware sim_hw = {
	.info = SNDRV_PCM_INFO_INTERLEAVED | SNDRV_PCM_INFO_BLOCK_TRANSFER,
	.formats = SNDRV_PCM_FMTBIT_S16_LE | SNDRV_PCM_FMTBIT_S24_LE |
		   SNDRV_PCM_FMTBIT_S32_LE,
	.rates = SNDRV_PCM_RATE_8000 | SNDRV_PCM_RATE_16000 |
		 SNDRV_PCM_RATE_22050 | SNDRV_PCM_RATE_32000 |
		 SNDRV_PCM_RATE_44100 | SNDRV_PCM_RATE_48000 |
		 SNDRV_PCM_RATE_88200 | SNDRV_PCM_RATE_96000 |
		 SNDRV_PCM_RATE_176400 | SNDRV_PCM_RATE_192000,
	.rate_min = 8000,
	.rate_max = 192000,
	.channels_min = 1,
	.channels_max = 2,
	.buffer_bytes_max = SIM_AUD_DMA_BYTES,
	.period_bytes_min = 256,
	.period_bytes_max = 64 * 1024,
	.periods_min = 2,
	.periods_max = 32,
};

static u32 fmt_to_bits(snd_pcm_format_t fmt)
{
	switch (fmt) {
	case SNDRV_PCM_FORMAT_S24_LE:
		return 24u;
	case SNDRV_PCM_FORMAT_S32_LE:
		return 32u;
	default:
		return 16u;
	}
}

static void ctl_push_locked(struct sim_audio_dev *a, u32 type,
			    u32 ev_a, u32 ev_b, u32 ev_c, u32 ev_d)
{
	if (a->ctl_count >= SIM_CTL_QUEUE_CAP) {
		a->ctl_rpos = (a->ctl_rpos + 1) % SIM_CTL_QUEUE_CAP;
		a->ctl_count--;
	}
	a->ctl_q[a->ctl_wpos] = (struct sim_aud_ctl_evt){ type, ev_a, ev_b, ev_c, ev_d };
	a->ctl_wpos = (a->ctl_wpos + 1) % SIM_CTL_QUEUE_CAP;
	a->ctl_count++;
}

static void ring_push_locked(u8 *ring, size_t *rpos, size_t *wpos, size_t *count,
			     const u8 *src, size_t n)
{
	size_t first, drop;
	if (!n)
		return;
	if (n >= SIM_AUD_RING_BYTES) {
		src += n - SIM_AUD_RING_BYTES;
		n = SIM_AUD_RING_BYTES;
		*rpos = 0;
		*wpos = 0;
		*count = 0;
	}
	if (*count + n > SIM_AUD_RING_BYTES) {
		drop = (*count + n) - SIM_AUD_RING_BYTES;
		*rpos = (*rpos + drop) % SIM_AUD_RING_BYTES;
		*count -= drop;
	}
	first = min(n, SIM_AUD_RING_BYTES - *wpos);
	if (src)
		memcpy(ring + *wpos, src, first);
	else
		memset(ring + *wpos, 0, first);
	if (n > first) {
		if (src)
			memcpy(ring, src + first, n - first);
		else
			memset(ring, 0, n - first);
	}
	*wpos = (*wpos + n) % SIM_AUD_RING_BYTES;
	*count += n;
}

static size_t ring_pop_locked(u8 *ring, size_t *rpos, size_t *count, u8 *dst, size_t n)
{
	size_t take = min(n, *count);
	size_t first;
	if (!take)
		return 0;
	first = min(take, SIM_AUD_RING_BYTES - *rpos);
	memcpy(dst, ring + *rpos, first);
	if (take > first)
		memcpy(dst + first, ring, take - first);
	*rpos = (*rpos + take) % SIM_AUD_RING_BYTES;
	*count -= take;
	return take;
}

static u32 tick_frames(u32 rate, u32 *rem)
{
	u32 num = rate + *rem;
	u32 f = num / 100u;
	*rem = num % 100u;
	return f ? f : 1u;
}

static enum hrtimer_restart sim_pb_timer_cb(struct hrtimer *t)
{
	struct sim_audio_dev *a = container_of(t, struct sim_audio_dev, pb_timer);
	unsigned long flags;
	bool elapsed = false, keep = false;
	struct snd_pcm_substream *sub = NULL;

	spin_lock_irqsave(&a->lock, flags);
	if (a->pb_running && a->pb_sub && a->pb_buf_bytes > 0 && a->pb_frame_bytes > 0) {
		struct snd_pcm_runtime *rt = a->pb_sub->runtime;
		u32 frames_tick = tick_frames(a->pb_rate, &a->pb_frame_rem);
		size_t bytes_tick = (size_t)frames_tick * a->pb_frame_bytes;
		snd_pcm_uframes_t appl = rt->control ? READ_ONCE(rt->control->appl_ptr) : 0;
		snd_pcm_uframes_t avail_frames = 0;
		size_t avail_bytes, real_bytes, sil_bytes, left;

		if (rt->boundary) {
			if (appl >= a->pb_consumed_frames)
				avail_frames = appl - a->pb_consumed_frames;
			else
				avail_frames = (rt->boundary - a->pb_consumed_frames) + appl;
			if (avail_frames > rt->buffer_size)
				avail_frames = 0;
		}
		avail_bytes = (size_t)avail_frames * a->pb_frame_bytes;
		real_bytes = min(bytes_tick, avail_bytes);
		sil_bytes = bytes_tick - real_bytes;

		left = real_bytes;
		while (left > 0) {
			size_t chunk = min(left, a->pb_buf_bytes - a->pb_pos_bytes);
			ring_push_locked(a->pb_ring, &a->pb_rpos, &a->pb_wpos, &a->pb_count,
					 a->pb_dma + a->pb_pos_bytes, chunk);
			a->pb_pos_bytes = (a->pb_pos_bytes + chunk) % a->pb_buf_bytes;
			left -= chunk;
		}
		if (rt->boundary && real_bytes) {
			snd_pcm_uframes_t df = real_bytes / a->pb_frame_bytes;
			a->pb_consumed_frames = (a->pb_consumed_frames + df) % rt->boundary;
		}
		if (sil_bytes > 0) {
			ring_push_locked(a->pb_ring, &a->pb_rpos, &a->pb_wpos, &a->pb_count,
					 NULL, sil_bytes);
			a->pb_pos_bytes = (a->pb_pos_bytes + sil_bytes) % a->pb_buf_bytes;
		}

		a->pb_period_acc += bytes_tick;
		if (a->pb_period_bytes && a->pb_period_acc >= a->pb_period_bytes) {
			a->pb_period_acc %= a->pb_period_bytes;
			elapsed = true;
		}
		sub = a->pb_sub;
		keep = a->pb_running;
	}
	spin_unlock_irqrestore(&a->lock, flags);

	if (elapsed && sub)
		snd_pcm_period_elapsed(sub);
	wake_up_interruptible(&a->read_wait);

	if (keep) {
		hrtimer_forward_now(t, ns_to_ktime(SIM_AUD_TICK_NS));
		return HRTIMER_RESTART;
	}
	return HRTIMER_NORESTART;
}

static enum hrtimer_restart sim_cap_timer_cb(struct hrtimer *t)
{
	struct sim_audio_dev *a = container_of(t, struct sim_audio_dev, cap_timer);
	unsigned long flags;
	bool elapsed = false, keep = false;
	struct snd_pcm_substream *sub = NULL;

	spin_lock_irqsave(&a->lock, flags);
	if (a->cap_running && a->cap_sub && a->cap_buf_bytes > 0 && a->cap_frame_bytes > 0) {
		u32 frames_tick = tick_frames(a->cap_rate, &a->cap_frame_rem);
		size_t bytes_tick = (size_t)frames_tick * a->cap_frame_bytes;
		size_t left = bytes_tick;

		while (left > 0) {
			size_t chunk = min(left, a->cap_buf_bytes - a->cap_pos_bytes);
			size_t got = ring_pop_locked(a->cap_ring, &a->cap_rpos, &a->cap_count,
						     a->cap_dma + a->cap_pos_bytes, chunk);
			if (got < chunk)
				memset(a->cap_dma + a->cap_pos_bytes + got, 0, chunk - got);
			a->cap_pos_bytes = (a->cap_pos_bytes + chunk) % a->cap_buf_bytes;
			left -= chunk;
		}
		a->cap_period_acc += bytes_tick;
		if (a->cap_period_bytes && a->cap_period_acc >= a->cap_period_bytes) {
			a->cap_period_acc %= a->cap_period_bytes;
			elapsed = true;
		}
		sub = a->cap_sub;
		keep = a->cap_running;
	}
	spin_unlock_irqrestore(&a->lock, flags);

	if (elapsed && sub)
		snd_pcm_period_elapsed(sub);

	if (keep) {
		hrtimer_forward_now(t, ns_to_ktime(SIM_AUD_TICK_NS));
		return HRTIMER_RESTART;
	}
	return HRTIMER_NORESTART;
}

/* Playback PCM ops */
static int sim_pb_open(struct snd_pcm_substream *sub)
{
	struct sim_audio_dev *a = snd_pcm_substream_chip(sub);
	sub->runtime->hw = sim_hw;
	sub->runtime->dma_area = a->pb_dma;
	sub->runtime->dma_bytes = SIM_AUD_DMA_BYTES;
	return snd_pcm_hw_constraint_integer(sub->runtime, SNDRV_PCM_HW_PARAM_PERIODS);
}

static int sim_pb_close(struct snd_pcm_substream *sub)
{
	struct sim_audio_dev *a = snd_pcm_substream_chip(sub);
	unsigned long flags;
	spin_lock_irqsave(&a->lock, flags);
	if (a->pb_sub == sub) {
		a->pb_running = false;
		a->pb_sub = NULL;
	}
	spin_unlock_irqrestore(&a->lock, flags);
	hrtimer_cancel(&a->pb_timer);
	return 0;
}

static int sim_pb_hw_params(struct snd_pcm_substream *sub, struct snd_pcm_hw_params *params)
{
	sub->runtime->dma_area = g_aud->pb_dma;
	sub->runtime->dma_bytes = params_buffer_bytes(params);
	return 0;
}

static int sim_pb_prepare(struct snd_pcm_substream *sub)
{
	struct sim_audio_dev *a = snd_pcm_substream_chip(sub);
	unsigned long flags;
	u32 rate = sub->runtime->rate ? sub->runtime->rate : 48000u;
	u32 ch = sub->runtime->channels ? sub->runtime->channels : 2u;
	u32 bits = fmt_to_bits(sub->runtime->format);
	size_t fbytes = frames_to_bytes(sub->runtime, 1);

	spin_lock_irqsave(&a->lock, flags);
	a->pb_sub = sub;
	a->pb_rate = rate;
	a->pb_ch = ch;
	a->pb_bits = bits;
	a->pb_frame_bytes = fbytes ? (u32)fbytes : (ch * (bits == 16 ? 2u : 4u));
	a->pb_frame_rem = 0;
	a->pb_buf_bytes = frames_to_bytes(sub->runtime, sub->runtime->buffer_size);
	a->pb_period_bytes = frames_to_bytes(sub->runtime, sub->runtime->period_size);
	a->pb_pos_bytes = 0;
	a->pb_period_acc = 0;
	a->pb_consumed_frames = 0;
	a->pb_rpos = a->pb_wpos = a->pb_count = 0;
	ctl_push_locked(a, 1, rate, ch, bits, 0);
	spin_unlock_irqrestore(&a->lock, flags);
	wake_up_interruptible(&a->ctl_wait);
	return 0;
}

static int sim_pb_trigger(struct snd_pcm_substream *sub, int cmd)
{
	struct sim_audio_dev *a = snd_pcm_substream_chip(sub);
	unsigned long flags;
	switch (cmd) {
	case SNDRV_PCM_TRIGGER_START:
	case SNDRV_PCM_TRIGGER_RESUME:
		spin_lock_irqsave(&a->lock, flags);
		a->pb_running = true;
		a->pb_sub = sub;
		spin_unlock_irqrestore(&a->lock, flags);
		hrtimer_start(&a->pb_timer, ns_to_ktime(SIM_AUD_TICK_NS), HRTIMER_MODE_REL);
		return 0;
	case SNDRV_PCM_TRIGGER_STOP:
	case SNDRV_PCM_TRIGGER_SUSPEND:
	case SNDRV_PCM_TRIGGER_PAUSE_PUSH:
		spin_lock_irqsave(&a->lock, flags);
		a->pb_running = false;
		spin_unlock_irqrestore(&a->lock, flags);
		hrtimer_try_to_cancel(&a->pb_timer);
		return 0;
	default:
		return -EINVAL;
	}
}

static snd_pcm_uframes_t sim_pb_pointer(struct snd_pcm_substream *sub)
{
	struct sim_audio_dev *a = snd_pcm_substream_chip(sub);
	unsigned long flags;
	size_t pos;
	spin_lock_irqsave(&a->lock, flags);
	pos = a->pb_pos_bytes;
	spin_unlock_irqrestore(&a->lock, flags);
	return bytes_to_frames(sub->runtime, pos);
}

static const struct snd_pcm_ops sim_pb_ops = {
	.open = sim_pb_open,
	.close = sim_pb_close,
	.ioctl = snd_pcm_lib_ioctl,
	.hw_params = sim_pb_hw_params,
	.prepare = sim_pb_prepare,
	.trigger = sim_pb_trigger,
	.pointer = sim_pb_pointer,
};

/* Capture PCM ops */
static int sim_cap_open(struct snd_pcm_substream *sub)
{
	struct sim_audio_dev *a = snd_pcm_substream_chip(sub);
	sub->runtime->hw = sim_hw;
	sub->runtime->dma_area = a->cap_dma;
	sub->runtime->dma_bytes = SIM_AUD_DMA_BYTES;
	return snd_pcm_hw_constraint_integer(sub->runtime, SNDRV_PCM_HW_PARAM_PERIODS);
}

static int sim_cap_close(struct snd_pcm_substream *sub)
{
	struct sim_audio_dev *a = snd_pcm_substream_chip(sub);
	unsigned long flags;
	spin_lock_irqsave(&a->lock, flags);
	if (a->cap_sub == sub) {
		a->cap_running = false;
		a->cap_sub = NULL;
		ctl_push_locked(a, 2, 0, a->cap_rate, a->cap_ch, a->cap_bits);
	}
	spin_unlock_irqrestore(&a->lock, flags);
	hrtimer_cancel(&a->cap_timer);
	wake_up_interruptible(&a->ctl_wait);
	return 0;
}

static int sim_cap_hw_params(struct snd_pcm_substream *sub, struct snd_pcm_hw_params *params)
{
	sub->runtime->dma_area = g_aud->cap_dma;
	sub->runtime->dma_bytes = params_buffer_bytes(params);
	return 0;
}

static int sim_cap_prepare(struct snd_pcm_substream *sub)
{
	struct sim_audio_dev *a = snd_pcm_substream_chip(sub);
	unsigned long flags;
	u32 rate = sub->runtime->rate ? sub->runtime->rate : 48000u;
	u32 ch = sub->runtime->channels ? sub->runtime->channels : 2u;
	u32 bits = fmt_to_bits(sub->runtime->format);
	size_t fbytes = frames_to_bytes(sub->runtime, 1);

	spin_lock_irqsave(&a->lock, flags);
	a->cap_sub = sub;
	a->cap_rate = rate;
	a->cap_ch = ch;
	a->cap_bits = bits;
	a->cap_frame_bytes = fbytes ? (u32)fbytes : (ch * (bits == 16 ? 2u : 4u));
	a->cap_frame_rem = 0;
	a->cap_buf_bytes = frames_to_bytes(sub->runtime, sub->runtime->buffer_size);
	a->cap_period_bytes = frames_to_bytes(sub->runtime, sub->runtime->period_size);
	a->cap_pos_bytes = 0;
	a->cap_period_acc = 0;
	a->cap_rpos = a->cap_wpos = a->cap_count = 0;
	spin_unlock_irqrestore(&a->lock, flags);
	return 0;
}

static int sim_cap_trigger(struct snd_pcm_substream *sub, int cmd)
{
	struct sim_audio_dev *a = snd_pcm_substream_chip(sub);
	unsigned long flags;
	switch (cmd) {
	case SNDRV_PCM_TRIGGER_START:
	case SNDRV_PCM_TRIGGER_RESUME:
		spin_lock_irqsave(&a->lock, flags);
		a->cap_running = true;
		a->cap_sub = sub;
		ctl_push_locked(a, 2, 1, a->cap_rate, a->cap_ch, a->cap_bits);
		spin_unlock_irqrestore(&a->lock, flags);
		wake_up_interruptible(&a->ctl_wait);
		hrtimer_start(&a->cap_timer, ns_to_ktime(SIM_AUD_TICK_NS), HRTIMER_MODE_REL);
		return 0;
	case SNDRV_PCM_TRIGGER_STOP:
	case SNDRV_PCM_TRIGGER_SUSPEND:
	case SNDRV_PCM_TRIGGER_PAUSE_PUSH:
		spin_lock_irqsave(&a->lock, flags);
		a->cap_running = false;
		ctl_push_locked(a, 2, 0, a->cap_rate, a->cap_ch, a->cap_bits);
		spin_unlock_irqrestore(&a->lock, flags);
		wake_up_interruptible(&a->ctl_wait);
		hrtimer_try_to_cancel(&a->cap_timer);
		return 0;
	default:
		return -EINVAL;
	}
}

static snd_pcm_uframes_t sim_cap_pointer(struct snd_pcm_substream *sub)
{
	struct sim_audio_dev *a = snd_pcm_substream_chip(sub);
	unsigned long flags;
	size_t pos;
	spin_lock_irqsave(&a->lock, flags);
	pos = a->cap_pos_bytes;
	spin_unlock_irqrestore(&a->lock, flags);
	return bytes_to_frames(sub->runtime, pos);
}

static const struct snd_pcm_ops sim_cap_ops = {
	.open = sim_cap_open,
	.close = sim_cap_close,
	.ioctl = snd_pcm_lib_ioctl,
	.hw_params = sim_cap_hw_params,
	.prepare = sim_cap_prepare,
	.trigger = sim_cap_trigger,
	.pointer = sim_cap_pointer,
};

/* Minimal ALSA mixer controls */
static int sim_vol_info(struct snd_kcontrol *kctl, struct snd_ctl_elem_info *uinfo)
{
	(void)kctl;
	uinfo->type = SNDRV_CTL_ELEM_TYPE_INTEGER;
	uinfo->count = 1;
	uinfo->value.integer.min = 0;
	uinfo->value.integer.max = 100;
	return 0;
}

static int sim_pb_vol_get(struct snd_kcontrol *kctl, struct snd_ctl_elem_value *ucontrol)
{
	(void)kctl;
	ucontrol->value.integer.value[0] = READ_ONCE(g_aud->pb_vol);
	return 0;
}

static int sim_pb_vol_put(struct snd_kcontrol *kctl, struct snd_ctl_elem_value *ucontrol)
{
	unsigned long flags;
	long v = clamp_t(long, ucontrol->value.integer.value[0], 0, 100);
	(void)kctl;
	if (v == READ_ONCE(g_aud->pb_vol))
		return 0;
	spin_lock_irqsave(&g_aud->lock, flags);
	g_aud->pb_vol = (int)v;
	ctl_push_locked(g_aud, 3, (u32)v, 0, 0, 0);
	spin_unlock_irqrestore(&g_aud->lock, flags);
	wake_up_interruptible(&g_aud->ctl_wait);
	return 1;
}

static int sim_cap_vol_get(struct snd_kcontrol *kctl, struct snd_ctl_elem_value *ucontrol)
{
	(void)kctl;
	ucontrol->value.integer.value[0] = READ_ONCE(g_aud->cap_vol);
	return 0;
}

static int sim_cap_vol_put(struct snd_kcontrol *kctl, struct snd_ctl_elem_value *ucontrol)
{
	long v = clamp_t(long, ucontrol->value.integer.value[0], 0, 100);
	(void)kctl;
	if (v == READ_ONCE(g_aud->cap_vol))
		return 0;
	WRITE_ONCE(g_aud->cap_vol, (int)v);
	return 1;
}

static const struct snd_kcontrol_new sim_pb_vol_ctl = {
	.iface = SNDRV_CTL_ELEM_IFACE_MIXER,
	.name = "Master Playback Volume",
	.info = sim_vol_info,
	.get = sim_pb_vol_get,
	.put = sim_pb_vol_put,
};

static const struct snd_kcontrol_new sim_cap_vol_ctl = {
	.iface = SNDRV_CTL_ELEM_IFACE_MIXER,
	.name = "Capture Volume",
	.info = sim_vol_info,
	.get = sim_cap_vol_get,
	.put = sim_cap_vol_put,
};

/* /dev/passport_sim_audio: read = playback PCM, write = capture PCM */
static __poll_t sim_aud_poll(struct file *f, poll_table *wait)
{
	unsigned long flags;
	size_t cnt;
	poll_wait(f, &g_aud->read_wait, wait);
	spin_lock_irqsave(&g_aud->lock, flags);
	cnt = g_aud->pb_count;
	spin_unlock_irqrestore(&g_aud->lock, flags);
	return (cnt > 0) ? (EPOLLIN | EPOLLRDNORM) : 0;
}

static ssize_t sim_aud_read(struct file *f, char __user *buf, size_t count, loff_t *ppos)
{
	size_t n;
	unsigned long flags;
	(void)f; (void)ppos;

	if (count > SIM_AUD_IO_CHUNK)
		count = SIM_AUD_IO_CHUNK;
	spin_lock_irqsave(&g_aud->lock, flags);
	n = ring_pop_locked(g_aud->pb_ring, &g_aud->pb_rpos, &g_aud->pb_count,
			    g_aud->read_tmp, count);
	spin_unlock_irqrestore(&g_aud->lock, flags);

	if (n == 0)
		return -EAGAIN;
	if (copy_to_user(buf, g_aud->read_tmp, n))
		return -EFAULT;
	return (ssize_t)n;
}

static ssize_t sim_aud_write(struct file *f, const char __user *buf, size_t count, loff_t *ppos)
{
	size_t n = min_t(size_t, count, SIM_AUD_IO_CHUNK);
	unsigned long flags;
	(void)f; (void)ppos;
	if (!n)
		return 0;
	if (copy_from_user(g_aud->write_tmp, buf, n))
		return -EFAULT;
	spin_lock_irqsave(&g_aud->lock, flags);
	ring_push_locked(g_aud->cap_ring, &g_aud->cap_rpos, &g_aud->cap_wpos,
			 &g_aud->cap_count, g_aud->write_tmp, n);
	spin_unlock_irqrestore(&g_aud->lock, flags);
	return (ssize_t)n;
}

static const struct file_operations sim_aud_fops = {
	.owner = THIS_MODULE,
	.read = sim_aud_read,
	.write = sim_aud_write,
	.poll = sim_aud_poll,
};

static struct miscdevice sim_aud_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "passport_sim_audio",
	.fops = &sim_aud_fops,
};

/* /dev/passport_sim_audio_ctl: fmt / capture ctl / mixer volume events */
static __poll_t sim_ctl_poll(struct file *f, poll_table *wait)
{
	unsigned long flags;
	size_t cnt;
	poll_wait(f, &g_aud->ctl_wait, wait);
	spin_lock_irqsave(&g_aud->lock, flags);
	cnt = g_aud->ctl_count;
	spin_unlock_irqrestore(&g_aud->lock, flags);
	return (cnt > 0) ? (EPOLLIN | EPOLLRDNORM) : 0;
}

static ssize_t sim_ctl_read(struct file *f, char __user *buf, size_t count, loff_t *ppos)
{
	struct sim_aud_ctl_evt ev;
	unsigned long flags;
	(void)f; (void)ppos;
	if (count < sizeof(ev))
		return -EINVAL;
	spin_lock_irqsave(&g_aud->lock, flags);
	if (g_aud->ctl_count == 0) {
		spin_unlock_irqrestore(&g_aud->lock, flags);
		return -EAGAIN;
	}
	ev = g_aud->ctl_q[g_aud->ctl_rpos];
	g_aud->ctl_rpos = (g_aud->ctl_rpos + 1) % SIM_CTL_QUEUE_CAP;
	g_aud->ctl_count--;
	spin_unlock_irqrestore(&g_aud->lock, flags);
	if (copy_to_user(buf, &ev, sizeof(ev)))
		return -EFAULT;
	return sizeof(ev);
}

static const struct file_operations sim_ctl_fops = {
	.owner = THIS_MODULE,
	.read = sim_ctl_read,
	.poll = sim_ctl_poll,
};

static struct miscdevice sim_ctl_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "passport_sim_audio_ctl",
	.fops = &sim_ctl_fops,
};

static int __init sim_aud_init(void)
{
	struct snd_card *card;
	int ret;

	g_pdev = platform_device_register_simple("passport-sim-audio", -1, NULL, 0);
	if (IS_ERR(g_pdev))
		return PTR_ERR(g_pdev);

	ret = snd_card_new(&g_pdev->dev, -1, "Passport-TAC5242", THIS_MODULE,
			   sizeof(struct sim_audio_dev), &card);
	if (ret < 0)
		return ret;

	g_aud = card->private_data;
	g_aud->card = card;
	g_aud->pb_ring = vzalloc(SIM_AUD_RING_BYTES);
	g_aud->cap_ring = vzalloc(SIM_AUD_RING_BYTES);
	g_aud->read_tmp = vzalloc(SIM_AUD_IO_CHUNK);
	g_aud->write_tmp = vzalloc(SIM_AUD_IO_CHUNK);
	g_aud->pb_dma = vzalloc(SIM_AUD_DMA_BYTES);
	g_aud->cap_dma = vzalloc(SIM_AUD_DMA_BYTES);
	if (!g_aud->pb_ring || !g_aud->cap_ring || !g_aud->read_tmp ||
	    !g_aud->write_tmp || !g_aud->pb_dma || !g_aud->cap_dma) {
		ret = -ENOMEM;
		goto err;
	}
	g_aud->pb_rate = g_aud->cap_rate = 48000u;
	g_aud->pb_ch = g_aud->cap_ch = 2u;
	g_aud->pb_bits = g_aud->cap_bits = 16u;
	g_aud->pb_frame_bytes = g_aud->cap_frame_bytes = 4u;
	g_aud->pb_vol = 80;
	g_aud->cap_vol = 100;

	spin_lock_init(&g_aud->lock);
	init_waitqueue_head(&g_aud->read_wait);
	init_waitqueue_head(&g_aud->ctl_wait);
	hrtimer_init(&g_aud->pb_timer, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
	g_aud->pb_timer.function = sim_pb_timer_cb;
	hrtimer_init(&g_aud->cap_timer, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
	g_aud->cap_timer.function = sim_cap_timer_cb;

	strlcpy(card->driver, "passport-sim", sizeof(card->driver));
	strlcpy(card->shortname, "Passport-TAC5242", sizeof(card->shortname));
	strlcpy(card->longname, "Passport QEMU Virtual Audio (Passport-TAC5242)",
		sizeof(card->longname));

	ret = snd_pcm_new(card, "Passport-TAC5242 PCM", 0, 1, 1, &g_aud->pcm);
	if (ret < 0)
		goto err;
	g_aud->pcm->private_data = g_aud;
	strlcpy(g_aud->pcm->name, "Passport-TAC5242", sizeof(g_aud->pcm->name));
	snd_pcm_set_ops(g_aud->pcm, SNDRV_PCM_STREAM_PLAYBACK, &sim_pb_ops);
	snd_pcm_set_ops(g_aud->pcm, SNDRV_PCM_STREAM_CAPTURE, &sim_cap_ops);

	ret = snd_ctl_add(card, snd_ctl_new1(&sim_pb_vol_ctl, g_aud));
	if (ret < 0)
		goto err;
	ret = snd_ctl_add(card, snd_ctl_new1(&sim_cap_vol_ctl, g_aud));
	if (ret < 0)
		goto err;

	ret = snd_card_register(card);
	if (ret < 0)
		goto err;
	ret = misc_register(&sim_aud_misc);
	if (ret < 0)
		goto err;
	ret = misc_register(&sim_ctl_misc);
	if (ret < 0)
		goto err;

	pr_info("passport-sim-audio: registered duplex 'Passport-TAC5242' (S16/S24/S32, 8k..192kHz)\n");
	return 0;

err:
	if (g_aud) {
		vfree(g_aud->cap_dma);
		vfree(g_aud->pb_dma);
		vfree(g_aud->write_tmp);
		vfree(g_aud->read_tmp);
		vfree(g_aud->cap_ring);
		vfree(g_aud->pb_ring);
	}
	snd_card_free(card);
	platform_device_unregister(g_pdev);
	return ret;
}

static void __exit sim_aud_exit(void)
{
	misc_deregister(&sim_ctl_misc);
	misc_deregister(&sim_aud_misc);
	if (g_aud) {
		hrtimer_cancel(&g_aud->cap_timer);
		hrtimer_cancel(&g_aud->pb_timer);
		vfree(g_aud->cap_dma);
		vfree(g_aud->pb_dma);
		vfree(g_aud->write_tmp);
		vfree(g_aud->read_tmp);
		vfree(g_aud->cap_ring);
		vfree(g_aud->pb_ring);
		snd_card_free(g_aud->card);
	}
	platform_device_unregister(g_pdev);
}

module_init(sim_aud_init);
module_exit(sim_aud_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Passport QEMU duplex virtual ALSA card (Passport-TAC5242)");
