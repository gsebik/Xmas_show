#define _GNU_SOURCE
#include "dmx.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <asm/termbits.h>

// <termios.h> cannot be included alongside <asm/termbits.h> (both declare
// struct termios), so declare the two functions we need.
extern int tcdrain(int fd);
extern int tcflush(int fd, int queue_selector);
#ifndef TCIOFLUSH
#define TCIOFLUSH 2
#endif

#define DMX_SLOTS 512
#define DMX_BAUD  250000
#define BREAK_BAUD 83333          // ~108 us low with one zero byte
#define DMX_MAB_US 120

struct DmxOut {
    int      fd;
    int      mock;
    char     dev[128];
    uint8_t  last[DMX_SLOTS];
    int      last_count;
};

static int set_speed(int fd, unsigned speed) {
    struct termios2 tio;
    if (ioctl(fd, TCGETS2, &tio) < 0) return -1;
    tio.c_cflag &= ~(CBAUD | CBAUDEX);
    tio.c_cflag |= BOTHER;
    tio.c_ispeed = speed;
    tio.c_ospeed = speed;
    return ioctl(fd, TCSETS2, &tio);
}

DmxOut *dmx_open(const char *device, char *err, size_t errlen) {
    DmxOut *d = calloc(1, sizeof *d);
    if (!d) {
        if (err && errlen) snprintf(err, errlen, "out of memory");
        return NULL;
    }
    d->fd = -1;
    snprintf(d->dev, sizeof d->dev, "%s", device ? device : "");

    if (!device || !device[0] || !strcmp(device, "none")) {
        if (err && errlen) snprintf(err, errlen, "no DMX device configured");
        free(d);
        return NULL;
    }
    if (!strcmp(device, "mock")) {
        d->mock = 1;
        return d;
    }

    int fd = open(device, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) {
        if (err && errlen) snprintf(err, errlen, "cannot open DMX %s: %s", device, strerror(errno));
        free(d);
        return NULL;
    }
    fcntl(fd, F_SETFL, 0);

    struct termios2 tio;
    memset(&tio, 0, sizeof tio);
    if (ioctl(fd, TCGETS2, &tio) < 0) {
        if (err && errlen) snprintf(err, errlen, "DMX %s is not a serial port: %s", device, strerror(errno));
        close(fd);
        free(d);
        return NULL;
    }
    tio.c_cflag &= ~(CSIZE | PARENB | CRTSCTS);
    tio.c_cflag |= CS8 | CSTOPB | CLOCAL | CREAD;    // 8 data bits, 2 stop bits
    tio.c_iflag &= ~(IXON | IXOFF | IXANY);
    tio.c_lflag &= ~(ICANON | ECHO | ECHOE | ISIG);
    tio.c_oflag &= ~OPOST;
    tio.c_cc[VMIN] = 0;
    tio.c_cc[VTIME] = 0;
    tio.c_cflag &= ~(CBAUD | CBAUDEX);
    tio.c_cflag |= BOTHER;
    tio.c_ispeed = DMX_BAUD;
    tio.c_ospeed = DMX_BAUD;
    if (ioctl(fd, TCSETS2, &tio) < 0) {
        if (err && errlen) snprintf(err, errlen, "cannot configure DMX %s: %s", device, strerror(errno));
        close(fd);
        free(d);
        return NULL;
    }
    tcflush(fd, TCIOFLUSH);
    d->fd = fd;
    return d;
}

void dmx_close(DmxOut *d) {
    if (!d) return;
    if (d->fd >= 0) close(d->fd);
    free(d);
}

int dmx_send(DmxOut *d, int universe, const uint8_t *slots, int count) {
    if (!d || !slots) return -1;
    if (universe != 1) return -1;              // single-port v1
    if (count <= 0) count = DMX_SLOTS;
    if (count > DMX_SLOTS) count = DMX_SLOTS;

    if (d->mock) {
        memcpy(d->last, slots, (size_t)count);
        d->last_count = count;
        return 0;
    }
    if (d->fd < 0) return -1;

    // Break: a slower zero byte is low for ~108 us, then a mark-after-break.
    unsigned char zero = 0;
    if (set_speed(d->fd, BREAK_BAUD) < 0) return -1;
    if (write(d->fd, &zero, 1) != 1) return -1;
    if (tcdrain(d->fd) < 0) return -1;
    usleep(DMX_MAB_US);
    if (set_speed(d->fd, DMX_BAUD) < 0) return -1;

    unsigned char frame[1 + DMX_SLOTS];
    frame[0] = 0;                              // start code
    memcpy(frame + 1, slots, (size_t)count);
    ssize_t want = (ssize_t)count + 1;
    ssize_t done = 0;
    while (done < want) {
        ssize_t n = write(d->fd, frame + done, (size_t)(want - done));
        if (n < 0) {
            if (errno == EAGAIN) { usleep(200); continue; }
            return -1;
        }
        done += n;
    }
    tcdrain(d->fd);
    memcpy(d->last, slots, (size_t)count);
    d->last_count = count;
    return 0;
}

int dmx_last(const DmxOut *d, uint8_t *slots, int count) {
    if (!d || !slots || d->last_count == 0) return -1;
    if (count > d->last_count) count = d->last_count;
    memcpy(slots, d->last, (size_t)count);
    return count;
}
