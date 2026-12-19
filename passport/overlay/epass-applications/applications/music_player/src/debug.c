#define _POSIX_C_SOURCE 200809L
#include "debug.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

enum {
    PAGE_SIZE_BYTES = 4096,
    I2S0_BASE_ADDR = 0x01C22000u,
    DMA_BASE_ADDR = 0x01C02000u,
    CCU_BASE_ADDR = 0x01C20000u,
    I2S_FIFO_TX_PHYS = 0x01C2200Cu,
};

typedef struct {
    bool ok;
    int err;
    uint32_t da_ctl, da_fmt0, da_fmt1, da_fctl, da_fsta;
    uint32_t da_int, da_ista, da_clkd, da_txcnt, da_txchsel, da_txchmap;
    uint32_t dma_irq_en, dma_irq_pend;
    uint32_t ndma_cfg[4], ndma_src[4], ndma_dst[4], ndma_bcnt[4];
    uint32_t ccu_pll_audio, ccu_gate2, ccu_i2s_clk, ccu_rst2;
    uint32_t pio_pa_cfg0, pio_pe_cfg0;
} hw_regs_t;

static bool read_page_regs(uint32_t phys_base, const uint32_t *offsets,
                           uint32_t *values, size_t count, int *err_out)
{
    int fd = open("/dev/mem", O_RDONLY | O_SYNC);
    if (fd < 0) {
        if (err_out)
            *err_out = errno;
        return false;
    }
    void *map = mmap(NULL, PAGE_SIZE_BYTES, PROT_READ, MAP_SHARED, fd, (off_t)phys_base);
    if (map == MAP_FAILED) {
        if (err_out)
            *err_out = errno;
        close(fd);
        return false;
    }
    const volatile uint32_t *base = (const volatile uint32_t *)map;
    for (size_t i = 0; i < count; ++i)
        values[i] = base[offsets[i] >> 2];
    munmap(map, PAGE_SIZE_BYTES);
    close(fd);
    return true;
}

static void capture_hw_regs(hw_regs_t *regs)
{
    memset(regs, 0, sizeof(*regs));
    static const uint32_t i2s_off[] = {
        0x00, 0x04, 0x08, 0x14, 0x18, 0x1C, 0x20, 0x24, 0x28, 0x30, 0x34
    };
    uint32_t i2s_val[11] = {0};
    if (!read_page_regs(I2S0_BASE_ADDR, i2s_off, i2s_val, 11, &regs->err))
        return;
    regs->da_ctl = i2s_val[0];
    regs->da_fmt0 = i2s_val[1];
    regs->da_fmt1 = i2s_val[2];
    regs->da_fctl = i2s_val[3];
    regs->da_fsta = i2s_val[4];
    regs->da_int = i2s_val[5];
    regs->da_ista = i2s_val[6];
    regs->da_clkd = i2s_val[7];
    regs->da_txcnt = i2s_val[8];
    regs->da_txchsel = i2s_val[9];
    regs->da_txchmap = i2s_val[10];

    static const uint32_t dma_off[] = {
        0x000, 0x004,
        0x100, 0x104, 0x108, 0x10C,
        0x120, 0x124, 0x128, 0x12C,
        0x140, 0x144, 0x148, 0x14C,
        0x160, 0x164, 0x168, 0x16C,
    };
    uint32_t dma_val[18] = {0};
    if (!read_page_regs(DMA_BASE_ADDR, dma_off, dma_val, 18, &regs->err))
        return;
    regs->dma_irq_en = dma_val[0];
    regs->dma_irq_pend = dma_val[1];
    for (unsigned ch = 0; ch < 4; ++ch) {
        regs->ndma_cfg[ch] = dma_val[2 + ch * 4 + 0];
        regs->ndma_src[ch] = dma_val[2 + ch * 4 + 1];
        regs->ndma_dst[ch] = dma_val[2 + ch * 4 + 2];
        regs->ndma_bcnt[ch] = dma_val[2 + ch * 4 + 3];
    }

    static const uint32_t ccu_off[] = {0x008, 0x068, 0x0B0, 0x2D0, 0x800, 0x890};
    uint32_t ccu_val[6] = {0};
    if (!read_page_regs(CCU_BASE_ADDR, ccu_off, ccu_val, 6, &regs->err))
        return;
    regs->ccu_pll_audio = ccu_val[0];
    regs->ccu_gate2 = ccu_val[1];
    regs->ccu_i2s_clk = ccu_val[2];
    regs->ccu_rst2 = ccu_val[3];
    regs->pio_pa_cfg0 = ccu_val[4];
    regs->pio_pe_cfg0 = ccu_val[5];
    regs->ok = true;
}

static void read_proc_file(const char *path, char *buf, size_t size)
{
    buf[0] = '\0';
    FILE *f = fopen(path, "r");
    if (!f) {
        snprintf(buf, size, "open err %d", errno);
        return;
    }
    size_t n = fread(buf, 1, size - 1, f);
    buf[n] = '\0';
    fclose(f);
}

static void compact_proc_lines(const char *src, char *dst, size_t dst_size)
{
    size_t di = 0;
    for (size_t si = 0; src[si] && di + 1 < dst_size; ++si) {
        char c = src[si];
        if (c == '\r')
            continue;
        dst[di++] = c;
    }
    while (di > 0 && dst[di - 1] == '\n')
        --di;
    dst[di] = '\0';
}

const char *music_debug_title(unsigned page)
{
    switch (page % MUSIC_DEBUG_PAGES) {
    case 0: return "调试状态 1/4: Audio + ALSA";
    case 1: return "调试状态 2/4: I2S0 / DMA 寄存器";
    case 2: return "调试状态 3/4: 位深对比测试";
    default: return "调试状态 4/4: 音源对比测试";
    }
}

const char *music_debug_hint(unsigned page)
{
    switch (page % MUSIC_DEBUG_PAGES) {
    case 0:
    case 1:
        return "1/2 翻页   3 刷新   4 关闭";
    case 2:
        return "1/2 翻页   3 切换16/24bit   4 关闭";
    default:
        return "1/2 翻页   3 切换1kHz测试音   4 关闭";
    }
}

static void format_page0(const music_audio_t *audio, int codec_card, char *out, size_t out_size)
{
    static const char *const states[] = {
        "LOAD", "PLAY", "PAUSE", "DONE", "BAD", "NOCARD", "ERR", "SWITCH"
    };
    int st = atomic_load(&audio->state);
    const char *st_name = (st >= 0 && st < 8) ? states[st] : "?";
    unsigned bits = atomic_load(&audio->pcm_bits);
    bool f16 = atomic_load(&audio->force_16bit);
    bool tone = atomic_load(&audio->test_tone);

    char hw[384], st_buf[384], hw_c[384], st_c[384];
    if (codec_card >= 0) {
        char p1[96], p2[96];
        snprintf(p1, sizeof(p1), "/proc/asound/card%d/pcm0p/sub0/hw_params", codec_card);
        snprintf(p2, sizeof(p2), "/proc/asound/card%d/pcm0p/sub0/status", codec_card);
        read_proc_file(p1, hw, sizeof(hw));
        read_proc_file(p2, st_buf, sizeof(st_buf));
    } else {
        snprintf(hw, sizeof(hw), "no card");
        snprintf(st_buf, sizeof(st_buf), "no card");
    }
    compact_proc_lines(hw, hw_c, sizeof(hw_c));
    compact_proc_lines(st_buf, st_c, sizeof(st_c));

    snprintf(out, out_size,
             "card=%d bits=%u state=%s pre=%u f16=%d tone=%d\n"
             "open24=%d (%s)\n"
             "open16=%d (%s)\n"
             "wr_ok=%u epipe=%u recov=%u err=%u(%d) part=%u\n"
             "frames=%u req=%u ack=%u nz=%u\n"
             "min=%d max=%d\n"
             "w0..3: %08X %08X %08X %08X\n"
             "--- hw_params ---\n%s\n"
             "--- status ---\n%s",
             codec_card, bits, st_name, atomic_load(&audio->prestart_ok),
             (int)f16, (int)tone,
             atomic_load(&audio->open24_rc),
             audio->open24_err[0] ? audio->open24_err : "ok",
             atomic_load(&audio->open16_rc),
             audio->open16_err[0] ? audio->open16_err : "-",
             atomic_load(&audio->writes_ok),
             atomic_load(&audio->writes_epipe),
             atomic_load(&audio->recov_count),
             atomic_load(&audio->writes_err),
             atomic_load(&audio->last_errno),
             atomic_load(&audio->partial_writes),
             atomic_load(&audio->frames_written),
             atomic_load(&audio->last_req_frames),
             atomic_load(&audio->last_ack_frames),
             atomic_load(&audio->nonzero_words),
             atomic_load(&audio->sample_min),
             atomic_load(&audio->sample_max),
             atomic_load(&audio->sample_words[0]),
             atomic_load(&audio->sample_words[1]),
             atomic_load(&audio->sample_words[2]),
             atomic_load(&audio->sample_words[3]),
             hw_c, st_c);
}

static void format_page1(char *out, size_t out_size)
{
    hw_regs_t r;
    capture_hw_regs(&r);
    if (!r.ok) {
        snprintf(out, out_size, "mmap /dev/mem failed: errno=%d (%s)", r.err, strerror(r.err));
        return;
    }

    int active = -1;
    for (int ch = 0; ch < 4; ++ch) {
        if (r.ndma_dst[ch] == I2S_FIFO_TX_PHYS) {
            active = ch;
            break;
        }
    }
    int c = active >= 0 ? active : 0;
    uint32_t cfg = r.ndma_cfg[c];
    unsigned dst_w = (cfg >> 24) & 3u;
    unsigned dst_b = (cfg >> 23) & 1u;
    unsigned dst_drq = (cfg >> 16) & 0x1fu;
    unsigned src_w = (cfg >> 8) & 3u;
    unsigned src_b = (cfg >> 7) & 1u;

    unsigned sr = (r.da_fmt0 >> 4) & 3u;
    unsigned wss = (r.da_fmt0 >> 2) & 3u;
    unsigned fmt = r.da_fmt0 & 3u;
    unsigned txim = (r.da_fctl >> 2) & 1u;
    unsigned txtl = (r.da_fctl >> 12) & 0x7fu;

    snprintf(out, out_size,
             "I2S0 CTL=%08X (GL=%u TX=%u SDO=%u M=%u)\n"
             "FMT0=%08X (SR=%u WSS=%u FMT=%u)\n"
             "FMT1=%08X FCTL=%08X (TXIM=%u TXTL=%u)\n"
             "FSTA=%08X (TXE=%u CNT=%u)\n"
             "INT=%08X ISTA=%08X CLKD=%08X\n"
             "TXCNT=%08X CHSEL=%08X MAP=%08X\n"
             "NDMA ch=%d (match=%d) EN=%08X P=%08X\n"
             "CFG=%08X (DW=%u DB=%u DRQ=%02X SW=%u SB=%u)\n"
             "SRC=%08X DST=%08X BCNT=%08X\n"
             "CCU PLL=%08X GATE2=%08X I2S=%08X\n"
             "PIO PA0=%08X PE0=%08X",
             r.da_ctl, r.da_ctl & 1u, (r.da_ctl >> 2) & 1u,
             (r.da_ctl >> 8) & 1u, (r.da_ctl >> 5) & 1u,
             r.da_fmt0, sr, wss, fmt,
             r.da_fmt1, r.da_fctl, txim, txtl,
             r.da_fsta, (r.da_fsta >> 28) & 1u, (r.da_fsta >> 16) & 0xffu,
             r.da_int, r.da_ista, r.da_clkd,
             r.da_txcnt, r.da_txchsel, r.da_txchmap,
             c, active, r.dma_irq_en, r.dma_irq_pend,
             cfg, dst_w, dst_b, dst_drq, src_w, src_b,
             r.ndma_src[c], r.ndma_dst[c], r.ndma_bcnt[c],
             r.ccu_pll_audio, r.ccu_gate2, r.ccu_i2s_clk,
             r.pio_pa_cfg0, r.pio_pe_cfg0);
}

static void format_page2(const music_audio_t *audio, char *out, size_t out_size)
{
    bool f16 = atomic_load(&audio->force_16bit);
    unsigned bits = atomic_load(&audio->pcm_bits);
    snprintf(out, out_size,
             "当前位深模式: %s\n"
             "实际声卡打开位深: %u bit\n\n"
             "按 [3] 切换模式并重开声卡:\n"
             "  -> 自动模式: 优先 S24_LE (24-bit)\n"
             "  -> 强制模式: 仅用 S16_LE (16-bit)\n\n"
             "用途:\n"
             "  在同一套 24-bit 内核固件下，实时对比\n"
             "  16-bit 与 24-bit 播放是否只有 24-bit\n"
             "  出现零散冲激，排除其他外设干扰。",
             f16 ? "强制 16-bit (S16_LE)" : "自动优先 24-bit (S24_LE)",
             bits);
}

static void format_page3(const music_audio_t *audio, char *out, size_t out_size)
{
    bool tone = atomic_load(&audio->test_tone);
    unsigned vol = atomic_load(&audio->volume);
    snprintf(out, out_size,
             "当前音源: %s\n"
             "当前音量: %u%% (可用 1/2 退出后调音量)\n\n"
             "按 [3] 切换音源:\n"
             "  -> 曲库解码: 正常 WAV/MP3/FLAC 解码\n"
             "  -> 1kHz 正弦波: 纯软件生成 48kHz 正弦波\n\n"
             "用途:\n"
             "  绕过音频文件与解码器，直接向 ALSA\n"
             "  输出稳定 1kHz 正弦波样本，判断问题出在\n"
             "  解码链路还是内核 I2S/DMA。",
             tone ? "1 kHz 测试正弦波" : "曲库文件解码",
             vol);
}

void music_debug_format(const music_audio_t *audio, int codec_card, unsigned page,
                        char *out, size_t out_size)
{
    switch (page % MUSIC_DEBUG_PAGES) {
    case 0:
        format_page0(audio, codec_card, out, out_size);
        break;
    case 1:
        format_page1(out, out_size);
        break;
    case 2:
        format_page2(audio, out, out_size);
        break;
    default:
        format_page3(audio, out, out_size);
        break;
    }
}
