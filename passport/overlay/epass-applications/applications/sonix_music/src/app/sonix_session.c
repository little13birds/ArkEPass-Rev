#define _GNU_SOURCE
#include "sonix_session.h"

#include <errno.h>
#include <poll.h>
#include <stddef.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static int open_socket(void)
{
    return socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
}

static socklen_t address(struct sockaddr_un *addr)
{
    memset(addr, 0, sizeof(*addr));
    addr->sun_family = AF_UNIX;
    const char name[] = "arkepass.sonix.session";
    memcpy(addr->sun_path + 1, name, sizeof(name) - 1);
    return offsetof(struct sockaddr_un, sun_path) + sizeof(name);
}

static int connect_session(void)
{
    int fd = open_socket();
    if (fd < 0)
        return -1;
    struct sockaddr_un addr;
    socklen_t len = address(&addr);
    if (connect(fd, (struct sockaddr *)&addr, len) == 0)
        return fd;
    close(fd);
    return -1;
}

static void wait_session(int fd, char command, int timeout)
{
    if (fd < 0)
        return;
    if (send(fd, &command, 1, MSG_NOSIGNAL) == 1) {
        struct pollfd p = {.fd = fd, .events = POLLIN};
        int result;
        do {
            result = poll(&p, 1, timeout);
        } while (result < 0 && errno == EINTR);
        /* The service closes the connection after releasing its foreground
         * resources, or when it exits. No PID files or stale filesystem sockets. */
    }
    close(fd);
}

int sonix_session_start(sonix_session_t *session)
{
    *session = (sonix_session_t){.listener = -1, .client = -1};
    int fd = connect_session();
    if (fd >= 0) {
        wait_session(fd, 'R', -1);
        return SONIX_SESSION_CLIENT;
    }
    int listener = open_socket();
    if (listener < 0)
        return SONIX_SESSION_DIRECT;
    struct sockaddr_un addr;
    socklen_t len = address(&addr);
    if (bind(listener, (struct sockaddr *)&addr, len) != 0 ||
        listen(listener, 2) != 0) {
        int error = errno;
        close(listener);
        fd = connect_session();
        if (fd >= 0) {
            wait_session(fd, 'R', -1);
            return SONIX_SESSION_CLIENT;
        }
        return error == EADDRINUSE ? SONIX_SESSION_CLIENT : SONIX_SESSION_DIRECT;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(listener);
        return SONIX_SESSION_DIRECT;
    }
    if (pid > 0) {
        close(listener);
        wait_session(connect_session(), 'R', -1);
        (void)waitpid(pid, NULL, WNOHANG);
        return SONIX_SESSION_CLIENT;
    }
    (void)setsid();
    session->listener = listener;
    if (sonix_session_poll(session, 5000) != 1) {
        sonix_session_close(session);
        _exit(1);
    }
    return SONIX_SESSION_SERVER;
}

int sonix_session_stop_background(void)
{
    wait_session(connect_session(), 'S', 5000);
    return 0;
}

bool sonix_session_client_alive(const sonix_session_t *session)
{
    if (session->client < 0)
        return false;
    struct pollfd p = {.fd = session->client, .events = POLLRDHUP};
    return poll(&p, 1, 0) <= 0 ||
           !(p.revents & (POLLHUP | POLLRDHUP | POLLERR | POLLNVAL));
}

void sonix_session_detach(sonix_session_t *session)
{
    if (session->client >= 0) {
        close(session->client);
        session->client = -1;
    }
}

int sonix_session_poll(sonix_session_t *session, int timeout_ms)
{
    if (session->listener < 0 || session->client >= 0)
        return 0;
    struct pollfd p = {.fd = session->listener, .events = POLLIN};
    if (poll(&p, 1, timeout_ms) <= 0)
        return 0;
    int fd = accept4(session->listener, NULL, NULL, SOCK_CLOEXEC);
    if (fd < 0)
        return 0;
    struct ucred peer;
    socklen_t peer_len = sizeof(peer);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &peer_len) != 0 ||
        peer.uid != getuid()) {
        close(fd);
        return 0;
    }
    p = (struct pollfd){.fd = fd, .events = POLLIN};
    char command;
    if (poll(&p, 1, 500) <= 0 || recv(fd, &command, 1, 0) != 1) {
        close(fd);
        return 0;
    }
    if (command != 'R' && command != 'S') {
        close(fd);
        return 0;
    }
    session->client = fd;
    return command == 'R' ? 1 : -1;
}

void sonix_session_close(sonix_session_t *session)
{
    sonix_session_detach(session);
    if (session->listener >= 0) {
        close(session->listener);
        session->listener = -1;
    }
}
