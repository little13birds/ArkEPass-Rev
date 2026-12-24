#pragma once

#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

/* The codec shares clocks between capture and playback. A process holds one
 * exclusive lease for as long as it owns any PCM handle, including idle PCM.
 * Closing the descriptor or exiting releases it automatically. */
static inline int epass_audio_acquire(void)
{
    int fd = open("/tmp/epass-audio-focus.lock", O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0)
        return -1;
    if (flock(fd, LOCK_EX | LOCK_NB) == 0)
        return fd;
    int error = errno;
    close(fd);
    errno = error;
    return -1;
}

static inline void epass_audio_release(int *fd)
{
    if (*fd >= 0) {
        close(*fd);
        *fd = -1;
    }
}
