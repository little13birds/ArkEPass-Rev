#define _GNU_SOURCE
#include "sonix_session.h"
#include "epass_audio_focus.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    assert(argc == 2);
    if (!strcmp(argv[1], "busy") || !strcmp(argv[1], "free")) {
        int fd = epass_audio_acquire();
        assert((fd < 0) == !strcmp(argv[1], "busy"));
        epass_audio_release(&fd);
        return 0;
    }
    if (!strcmp(argv[1], "stop"))
        return sonix_session_stop_background();
    sonix_session_t session;
    int role = sonix_session_start(&session);
    if (role == SONIX_SESSION_CLIENT)
        return 0;
    assert(role == SONIX_SESSION_SERVER);
    int lease = epass_audio_acquire();
    assert(lease >= 0);
    unsigned attaches = 1;
    for (;;) {
        FILE *state = fopen("session-state", "w");
        assert(state);
        fprintf(state, "%ld %u\n", (long)getpid(), attaches);
        fclose(state);
        sonix_session_detach(&session);
        int result;
        do {
            result = sonix_session_poll(&session, 200);
        } while (!result);
        if (result < 0)
            break;
        ++attaches;
    }
    epass_audio_release(&lease);
    sonix_session_close(&session);
    return 0;
}
