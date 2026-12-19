#ifndef COLDPATH_PERF_REGION_H
#define COLDPATH_PERF_REGION_H

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    int directory;
    int control;
    int ack;
} perf_region;

static void perf_region_fail(const char *reason)
{
    fprintf(stderr, "perf region: %s\n", reason);
    exit(EXIT_FAILURE);
}

static int perf_region_fifo(int directory, const char *name, int mode)
{
    const int fd = openat(directory, name, mode | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    struct stat status;
    if (fd < 0 || fstat(fd, &status) != 0 || !S_ISFIFO(status.st_mode)) {
        perf_region_fail(name);
    }
    return fd;
}

static perf_region perf_region_open(void)
{
    const char *directory = getenv("COLDPATH_PMU_REGION_DIR");
    if (directory == NULL || *directory == '\0') {
        return (perf_region){-1, -1, -1};
    }
    perf_region region;
    region.directory = open(directory, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (region.directory < 0 || signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        perf_region_fail("cannot initialize the control channel");
    }
    region.ack = perf_region_fifo(region.directory, "ack", O_RDONLY);
    region.control = perf_region_fifo(region.directory, "control", O_WRONLY);
    return region;
}

static void perf_region_send(const perf_region *region, const char *command)
{
    if (region->control < 0) {
        return;
    }
    const size_t length = strlen(command);
    if (write(region->control, command, length) != (ssize_t)length) {
        perf_region_fail("cannot send a control command");
    }
    struct pollfd ready = {.fd = region->ack, .events = POLLIN};
    if (poll(&ready, 1, 3000) != 1 || !(ready.revents & POLLIN)) {
        perf_region_fail("no perf acknowledgement within 3 seconds or control channel closed");
    }
    char ack[16];
    const ssize_t received = read(region->ack, ack, sizeof(ack));
    /* perf writes one FIFO message, with a trailing NUL on current versions. */
    if ((received != 4 && (received != 5 || ack[4] != '\0')) || memcmp(ack, "ack\n", 4) != 0) {
        perf_region_fail("invalid perf acknowledgement");
    }
}

static void perf_region_close(const perf_region *region)
{
    if (region->control < 0) {
        return;
    }
    close(region->control);
    close(region->ack);
    const int marker = openat(region->directory, "complete", O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
    if (marker < 0 || close(marker) != 0) {
        perf_region_fail("cannot record completion of the measured batch");
    }
    close(region->directory);
}

#endif
