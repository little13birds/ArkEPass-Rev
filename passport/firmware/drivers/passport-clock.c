// SPDX-License-Identifier: GPL-2.0-only
/* Configure the CPU DAI once, without starting DMA or retaining a PCM. */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <tinyalsa/asoundlib.h>

static int passport_card(void)
{
    FILE *f = fopen("/proc/asound/cards", "r");
    char line[256];
    int card = -1;
    if (!f)
        return -1;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, "Passport-TAC5242") && sscanf(line, "%d", &card) == 1)
            break;
    }
    fclose(f);
    return card;
}

int main(void)
{
    struct pcm_config config = {
        .channels = 2, .rate = 48000, .format = PCM_FORMAT_S16_LE,
        .period_size = 512, .period_count = 4,
    };
    int card = -1;
    for (int tries = 0; tries < 10; ++tries) {
        card = passport_card();
        if (card >= 0)
            break;
        usleep(20000);
    }
    if (card < 0)
        return 1;
    struct pcm *pcm = pcm_open(card, 0, PCM_OUT, &config);
    if (!pcm || !pcm_is_ready(pcm)) {
        if (pcm) {
            fprintf(stderr, "Passport clock: %s\n", pcm_get_error(pcm));
            pcm_close(pcm);
        }
        return 1;
    }
    /* The init script redirects stdout to this controller's power/control.
     * Take the PM reference only after hw_params and before the last close. */
    int ok = write(STDOUT_FILENO, "on\n", 3) == 3;
    pcm_close(pcm);
    return ok ? 0 : 1;
}
