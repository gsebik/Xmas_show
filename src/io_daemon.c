#include "io_daemon.h"
#include "gpio.h"
#include "player.h"
#include "pwm_engine.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <syslog.h>

#define IO_NUM_LINES 8

// Last commanded pattern. With the PCA9685 the chip is write-only from this
// process's point of view (a full register read-back adds latency), so the
// shadow is what "query" and the ack report.
static int pwm_bits[IO_NUM_LINES];

static void bits_to_string(const int *values, char *out) {
    for (int i = 0; i < IO_NUM_LINES; ++i)
        out[i] = values[i] ? '1' : '0';
    out[IO_NUM_LINES] = '\0';
}

// Accepts exactly 8 '0'/'1' characters (any other character, e.g. a '.'
// separator matching the pattern-file convention, is skipped).
static int string_to_bits(const char *s, int *values_out) {
    int n = 0;
    for (const char *p = s; *p && n < IO_NUM_LINES; ++p) {
        if (*p == '0') values_out[n++] = 0;
        else if (*p == '1') values_out[n++] = 1;
    }
    return (n == IO_NUM_LINES) ? 0 : -1;
}

static void send_state_ack(int sock, struct sockaddr_in *client, socklen_t clen, int use_pwm) {
    int values[IO_NUM_LINES];
    if (use_pwm) memcpy(values, pwm_bits, sizeof values);
    else gpio_read_bits(led_lines, IO_NUM_LINES, values);
    char bits[IO_NUM_LINES + 1];
    bits_to_string(values, bits);

    char reply[128];
    snprintf(reply, sizeof(reply), "{\"ack\":\"ok\",\"leds\":\"%s\"}", bits);
    sendto(sock, reply, strlen(reply), 0, (struct sockaddr *)client, clen);
}

static void send_error_ack(int sock, struct sockaddr_in *client, socklen_t clen, const char *reason) {
    char reply[128];
    snprintf(reply, sizeof(reply), "{\"ack\":\"error\",\"reason\":\"%s\"}", reason);
    sendto(sock, reply, strlen(reply), 0, (struct sockaddr *)client, clen);
}

void run_io_daemon(int port, int use_pwm) {
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) { perror("io_daemon socket"); return; }

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // localhost only, never exposed externally

    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("io_daemon bind");
        close(sock);
        return;
    }

    // Short recv timeout so the loop periodically checks stop_requested
    // even when no commands are arriving.
    struct timeval tv = { .tv_sec = 0, .tv_usec = 200000 };
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    printf("IO daemon listening on 127.0.0.1:%d (%s control)\n", port,
           use_pwm ? "PCA9685 PWM" : "direct GPIO");
    syslog(LOG_INFO, "IO daemon listening on 127.0.0.1:%d", port);

    char buf[256];
    while (!stop_requested) {
        struct sockaddr_in client = {0};
        socklen_t clen = sizeof(client);

        ssize_t n = recvfrom(sock, buf, sizeof(buf) - 1, 0,
                              (struct sockaddr *)&client, &clen);
        if (n <= 0) continue;  // timeout or transient error -- loop back and recheck stop_requested
        buf[n] = '\0';

        // Belt-and-braces: the socket is already bound to loopback only,
        // but double check the sender is local too.
        if (client.sin_addr.s_addr != htonl(INADDR_LOOPBACK)) continue;

        char *p = strstr(buf, "\"leds\"");
        if (p) {
            char leds_str[16] = {0};
            int values[IO_NUM_LINES];
            if (sscanf(p, "\"leds\"%*[: ]\"%15[^\"]\"", leds_str) == 1 &&
                string_to_bits(leds_str, values) == 0) {
                if (use_pwm) {
                    // 0/1 -> 0 %/100 %: same on/off semantics and timing as
                    // the GPIO lines, so the controller's API is unchanged.
                    double pct[PCA9685_CHANNELS];
                    for (int i = 0; i < PCA9685_CHANNELS; ++i)
                        pct[i] = (i < IO_NUM_LINES && values[i]) ? 100.0 : 0.0;
                    pwm_set_pct(pct);
                    memcpy(pwm_bits, values, sizeof pwm_bits);
                } else {
                    gpio_write_bits(led_lines, IO_NUM_LINES, values);
                }
                send_state_ack(sock, &client, clen, use_pwm);
            } else {
                send_error_ack(sock, &client, clen, "leds must be 8 chars of 0/1");
            }
            continue;
        }

        if (strstr(buf, "\"query\"")) {
            send_state_ack(sock, &client, clen, use_pwm);
            continue;
        }

        send_error_ack(sock, &client, clen, "unknown command");
    }

    close(sock);
    printf("IO daemon stopped.\n");
}
