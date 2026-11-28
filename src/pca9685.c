#include "pca9685.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/i2c-dev.h>

#define REG_MODE1     0x00
#define REG_MODE2     0x01
#define REG_LED0_ON_L 0x06
#define REG_ALL_ON_L  0xFA
#define REG_PRESCALE  0xFE

#define MODE1_SLEEP   0x10
#define MODE1_AI      0x20
#define MODE1_RESTART 0x80
#define MODE2_INVRT   0x10
#define MODE2_OUTDRV  0x04

static int fd = -1;
static int is_mock = 0;
static long err_count = 0;

static int wr(const uint8_t *buf, int len) {
    if (is_mock) return 0;
    int n = write(fd, buf, len);
    if (n != len) { err_count++; return -1; }
    return 0;
}

static int wr_reg(uint8_t reg, uint8_t val) {
    uint8_t b[2] = { reg, val };
    return wr(b, 2);
}

static int rd_reg(uint8_t reg, uint8_t *val) {
    if (is_mock) { *val = 0; return 0; }
    if (write(fd, &reg, 1) != 1 || read(fd, val, 1) != 1) { err_count++; return -1; }
    return 0;
}

int pca9685_open(const char *dev, int addr) {
    err_count = 0;
    if (strcmp(dev, "mock") == 0) { is_mock = 1; fd = -2; return 0; }
    is_mock = 0;
    fd = open(dev, O_RDWR);
    if (fd < 0) return -1;
    if (ioctl(fd, I2C_SLAVE, addr) < 0) { int e = errno; close(fd); fd = -1; errno = e; return -1; }
    // Probe: reading MODE1 fails with a NACK if nothing answers at addr.
    uint8_t m1;
    if (rd_reg(REG_MODE1, &m1) < 0) { int e = errno; close(fd); fd = -1; errno = e ? e : EIO; return -1; }
    err_count = 0;
    return 0;
}

void pca9685_close(void) {
    if (fd >= 0) close(fd);
    fd = -1; is_mock = 0;
}

int pca9685_configure(double freq_hz, double osc_hz, int invert,
                      double *actual_hz, int *prescale_out) {
    if (osc_hz <= 0) osc_hz = PCA9685_OSC_HZ;
    long ps = lround(osc_hz / (4096.0 * freq_hz)) - 1;
    if (ps < 3) ps = 3;
    if (ps > 255) ps = 255;
    if (actual_hz) *actual_hz = osc_hz / (4096.0 * (ps + 1));
    if (prescale_out) *prescale_out = (int)ps;
    if (is_mock) return 0;

    uint8_t mode2 = MODE2_OUTDRV | (invert ? MODE2_INVRT : 0);

    // Already running with these settings? Leave it alone (no blink).
    uint8_t m1, m2, cur_ps;
    if (rd_reg(REG_MODE1, &m1) == 0 && rd_reg(REG_MODE2, &m2) == 0 &&
        rd_reg(REG_PRESCALE, &cur_ps) == 0 &&
        !(m1 & MODE1_SLEEP) && (m1 & MODE1_AI) && m2 == mode2 && cur_ps == ps)
        return 0;

    // PRE_SCALE can only be written while the oscillator sleeps.
    if (wr_reg(REG_MODE1, MODE1_SLEEP) < 0) return -1;
    if (wr_reg(REG_MODE2, mode2) < 0) return -1;
    if (wr_reg(REG_PRESCALE, (uint8_t)ps) < 0) return -1;
    if (wr_reg(REG_MODE1, MODE1_AI) < 0) return -1;      // wake, auto-increment
    usleep(1000);                                          // oscillator settle (>=500us)
    if (wr_reg(REG_MODE1, MODE1_AI | MODE1_RESTART) < 0) return -1;
    return 0;
}

int pca9685_burst_bytes(int n) { return 2 + 4 * n; }

int pca9685_write(int first, int n, const uint16_t *vals) {
    if (first < 0 || n <= 0 || first + n > PCA9685_CHANNELS) return -1;
    uint8_t buf[1 + 4 * PCA9685_CHANNELS];
    buf[0] = REG_LED0_ON_L + 4 * first;
    for (int i = 0; i < n; ++i) {
        uint16_t v = vals[i] > 4095 ? 4095 : vals[i];
        uint16_t on, off;
        if (v == 0)         { on = 0;      off = 0x1000; }   // full off
        else if (v >= 4095) { on = 0x1000; off = 0;      }   // full on
        else {
            on  = (uint16_t)(((first + i) * 256) & 0xFFF);   // stagger: 16 slots
            off = (on + v) & 0xFFF;
        }
        uint8_t *p = &buf[1 + 4 * i];
        p[0] = on & 0xFF;  p[1] = on >> 8;
        p[2] = off & 0xFF; p[3] = off >> 8;
    }
    return wr(buf, 1 + 4 * n);
}

int pca9685_all_off(void) {
    uint8_t b[5] = { REG_ALL_ON_L, 0x00, 0x00, 0x00, 0x10 };
    return wr(b, 5);
}

long pca9685_error_count(void) { return err_count; }

long pca9685_bus_baud(const char *dev) {
    // /dev/i2c-N -> /proc/device-tree/aliases/i2cN -> node path -> clock-frequency
    const char *p = strrchr(dev, '-');
    if (!p) return 0;
    char path[256], node[160] = {0};
    snprintf(path, sizeof path, "/proc/device-tree/aliases/i2c%d", atoi(p + 1));
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    if (!fgets(node, sizeof node, f)) { fclose(f); return 0; }
    fclose(f);
    snprintf(path, sizeof path, "/proc/device-tree%s/clock-frequency", node);
    f = fopen(path, "rb");
    if (!f) return 100000;                 // property absent => kernel default
    uint8_t b[4];
    long hz = 0;
    if (fread(b, 1, 4, f) == 4) hz = ((long)b[0] << 24) | (b[1] << 16) | (b[2] << 8) | b[3];
    fclose(f);
    return hz;
}
