/**
 * V43 Christmas Lights Sequencer
 *
 * Real-time audio playback with synchronized LED control.
 * Supports MP3 (streaming) and WAV (mmap) formats.
 * Dynamic sample rate support (32kHz, 44.1kHz, 48kHz).
 *
 * Architecture:
 * =============
 *
 *     [Main Thread]
 *          |
 *          | spawns
 *          v
 *                     +-------------------+
 *                     |  Decoder Thread   | (MP3 only, normal priority)
 *                     |  - mpg123_read()  |
 *                     |  - fills ring buf |
 *                     +---------+---------+
 *                               | writes
 *                               v
 *                     +-------------------+
 *                     |    Ring Buffer    | (~3 sec at 48kHz stereo)
 *                     +---------+---------+
 *                               | reads
 *                               v
 * +-------------------+   +-------------------+
 * |    LED Thread     |   |   Audio Thread    | (SCHED_FIFO, prio 75)
 * | SCHED_FIFO prio80 |   |  - audio_read()   |
 * | - 10ms tick rate  |   |  - ALSA writei()  |
 * | - GPIO mmap write |   |  - 30ms period    |
 * | - checks stop_req |   |  - checks stop_req|
 * +-------------------+   +-------------------+
 *          |                       |
 *          v                       v
 *     [GPIO pins]            [ALSA/audio]
 *
 * Threading Model:
 * - LED thread:     SCHED_FIFO priority 80 (highest), 10ms period
 * - Audio thread:   SCHED_FIFO priority 75, 30ms period
 * - Decoder thread: Normal priority (MP3 only), runs ahead filling buffer
 *
 * Signal Handling:
 * - SIGTERM/SIGINT: Sets stop_requested flag, immediately turns off all LEDs
 * - Threads check stop_requested after each sleep and exit gracefully
 * - Main thread waits for threads to join, then cleans up GPIO
 *
 * For WAV files: mmap + mlock for hard real-time (no disk I/O during playback)
 * For MP3 files: Ring buffer with ~3 sec pre-buffer for soft real-time
 *
 * Capabilities required (non-root execution):
 * - cap_sys_rawio:  GPIO memory mapping (/dev/gpiomem access)
 * - cap_sys_nice:   SCHED_FIFO real-time scheduling
 */

#include "player.h"
#include "gpio.h"
#include "udp.h"
#include "io_daemon.h"
#include "pwm_engine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <syslog.h>
#include <signal.h>
#include <getopt.h>
#include <sys/mman.h>

#define MAX_SONG_NAME 64


volatile sig_atomic_t stop_requested = 0;

// Set while running in -i (direct IO daemon) mode. In that mode the shared
// GPIO lines may be driving real equipment (pantograph/headlights/mode) via
// external switching hardware, so a termination signal must NOT blindly
// clear them the way it does for the light show -- outputs are latched and
// stay exactly as last commanded (see io_daemon.h).
static int in_io_daemon_mode = 0;

void signal_handler(int sig)
{
    switch(sig)
    {
        case SIGINT:
        case SIGTERM:
            // Set flag for threads to check - they will exit their loops
            stop_requested = 1;
            if (!in_io_daemon_mode) {
                // Turn off LEDs immediately on forced termination (signal-safe GPIO write)
                gpio_all_off(led_lines, 8);
            }
            break;

        //case SIGCHLD:
        //case SIGTSTP:
        case SIGTTOU:
        case SIGTTIN:
        // ignore it
        break;
        default:
            break;
    }
}


void print_usage(const char *prog) {
    printf("Usage: %s [-v] [-o] [-m musicdir] [-s on|off] [-i port] [-L gpio|pwm|auto]\n"
           "          [--audio FILE] [--show FILE] [-p [PWM opts]] [songname]\n", prog);
    printf("  -v              Verbose mode (print GPIO timing stats)\n");
    printf("  -o              Turn off LEDs on exit (default: keep last state)\n");
    printf("  -m musicdir     Music directory (default: /home/linux/music/)\n");
    printf("  -s on|off       Turn all LEDs on or off and exit\n");
    printf("  -i port         Run as persistent direct-IO control daemon on\n");
    printf("                  127.0.0.1:port (see io_daemon.h). Never returns\n");
    printf("                  until SIGTERM/SIGINT; does not touch GPIO state\n");
    printf("                  on its own -- outputs stay exactly as commanded.\n");
    printf("  -L gpio|pwm|auto  Light output backend.\n");
    printf("                  gpio: 8 on/off GPIO lines (default, unchanged behaviour)\n");
    printf("                  pwm : PCA9685 over I2C; fails if the board is missing\n");
    printf("                  auto: PCA9685 if it answers, otherwise GPIO\n");
    printf("  -p              Same as -L pwm: drive 8 PCA9685 channels (I2C).\n");
    printf("                  Plays <song>.cls2 brightness files (or legacy .txt).\n");
    printf("  -c              With PWM output: measure I2C latency/jitter and exit\n");
    printf("  -t              With PWM output: run the built-in PWM demo show and exit\n");
    pwm_print_options();
    printf("  --audio FILE    Explicit audio file (absolute, or relative to -m)\n");
    printf("  --show FILE     Explicit light-show file (.cls2 or legacy .txt);\n");
    printf("                  format is detected by content. With both options\n");
    printf("                  no songname is needed.\n");
    printf("  songname        Play song directly (without .wav/.txt extension)\n");
    printf("  No args         Interactive menu mode\n");
}

// Turn all LEDs on
static void gpio_all_on(const unsigned int *lines, int count) {
    if (!gpio || gpio == MAP_FAILED)
        return;
    volatile uint32_t *GPSET0 = gpio + 0x1C / 4;
    uint32_t mask = 0;
    for (int i = 0; i < count; ++i)
        mask |= (1u << lines[i]);
    *GPSET0 = mask;
    __sync_synchronize();
}

int main(int argc, char *argv[]) {

    openlog("sequencer", LOG_PID | LOG_CONS, LOG_USER);

    // Parse command line options
    int opt;
    char *switch_mode = NULL;  // "on" or "off"
    int auto_off = 0;          // -o flag: turn off LEDs on exit
    int io_port = 0;           // -i flag: run as direct-IO control daemon on this UDP port
    int use_pwm = 0, do_calibrate = 0, do_demo = 0;
    int have_explicit_files = 0;
    // Light output backend: 0 = gpio (default), 1 = pwm (required), 2 = auto.
    enum { OUTPUT_GPIO = 0, OUTPUT_PWM, OUTPUT_AUTO } output_mode = OUTPUT_GPIO;
    PwmConfig pwm_cfg;
    pwm_config_default(&pwm_cfg);
    static struct option longopts[] = {
        {"audio", required_argument, 0, 1000},
        {"show",  required_argument, 0, 1001},
        {"rig",   required_argument, 0, 1002},
        {0, 0, 0, 0}
    };
    while ((opt = getopt_long(argc, argv, "vom:s:i:hpctL:" PWM_GETOPT, longopts, NULL)) != -1) {
        switch (opt) {
            case 1000:
                set_audio_file(optarg);
                have_explicit_files = 1;
                break;
            case 1001:
                set_show_file(optarg);
                have_explicit_files = 1;
                break;
            case 1002:
                set_rig_file(optarg);
                have_explicit_files = 1;
                break;
            case 'v':
                set_verbose_mode(1);
                pwm_cfg.verbose = 1;
                break;
            case 'p': output_mode = OUTPUT_PWM; break;
            case 'L':
                if (strcmp(optarg, "gpio") == 0)      output_mode = OUTPUT_GPIO;
                else if (strcmp(optarg, "pwm") == 0)  output_mode = OUTPUT_PWM;
                else if (strcmp(optarg, "auto") == 0) output_mode = OUTPUT_AUTO;
                else {
                    fprintf(stderr, "Invalid -L value: %s (use gpio, pwm or auto)\n", optarg);
                    return 1;
                }
                break;
            case 'c': do_calibrate = 1; break;
            case 't': do_demo = 1; break;
            case 'o':
                auto_off = 1;
                break;
            case 'm':
                set_music_dir(optarg);
                break;
            case 's':
                switch_mode = optarg;
                break;
            case 'i':
                io_port = atoi(optarg);
                break;
            case 'h':
                print_usage(argv[0]);
                return 0;
            default: {
                int r = pwm_parse_opt(&pwm_cfg, opt, optarg ? optarg : "");
                if (r != 1) {
                    if (r < 0) fprintf(stderr, "Invalid value for -%c\n", opt);
                    print_usage(argv[0]);
                    return 1;
                }
                break;
            }
        }
    }

    // Pass auto_off setting to player module
    set_auto_off(auto_off);

    if ((do_calibrate || do_demo) && output_mode == OUTPUT_GPIO) {
        fprintf(stderr, "-c and -t need PWM output (-p or -L auto)\n");
        return 1;
    }

    // Select the light output backend. In PWM mode the GPIO lines are left
    // completely untouched (not even switched to outputs), so GPIO and the
    // PCA9685 can be wired in parallel on the same lamp drivers: only the
    // active backend drives them.
    if (output_mode != OUTPUT_GPIO) {
        printf("Initializing PCA9685 PWM...\n");
        if (pwm_start(&pwm_cfg) == 0) {
            use_pwm = 1;
            set_pwm_mode(1);
            pwm_set_auto_off(auto_off);
            if (output_mode == OUTPUT_AUTO) printf("Output backend: PCA9685 (auto)\n");
        } else if (output_mode == OUTPUT_PWM) {
            return 1;
        } else {
            printf("PCA9685 not available, falling back to GPIO (auto)\n");
            syslog(LOG_WARNING, "PWM auto: PCA9685 unavailable, using GPIO");
        }
    }
    if (!use_pwm) {
        printf("Initializing GPIO...\n");
        gpio_init();
        gpio_set_outputs(led_lines, 8);
    }

    if (do_calibrate || do_demo) {
        if (!use_pwm) {
            fprintf(stderr, "-c and -t need the PCA9685 (not available)\n");
            gpio_cleanup();
            return 1;
        }
        int rc = 0;
        if (do_calibrate) rc = pwm_calibrate(500);
        else {
            Cls2Show demo;
            if (pwm_make_demo(&demo, pwm_cfg.channels) < 0) rc = 1;
            else {
                signal(SIGINT, signal_handler);
                signal(SIGTERM, signal_handler);
                pwm_show_thread(&demo);
                cls2_free(&demo);
                pwm_all_off();
            }
        }
        pwm_stop();
        return rc ? 1 : 0;
    }

    // Handle -s on/off switch mode
    if (switch_mode != NULL) {
        int on = strcmp(switch_mode, "on") == 0;
        if (!on && strcmp(switch_mode, "off") != 0) {
            fprintf(stderr, "Invalid switch mode: %s (use 'on' or 'off')\n", switch_mode);
            if (use_pwm) pwm_stop(); else gpio_cleanup();
            return 1;
        }
        printf("Turning all LEDs %s\n", on ? "ON" : "OFF");
        if (use_pwm) {
            if (on) pwm_set_all_pct(100); else pwm_all_off();
            pwm_stop();
        } else {
            if (on) gpio_all_on(led_lines, 8); else gpio_all_off(led_lines, 8);
            gpio_cleanup();
        }
        closelog();
        return 0;
    }

    // Handle -i direct IO daemon mode: a persistent process that lets the
    // Node.js controller set the shared light outputs directly, outside of
    // song playback. It uses whichever backend was selected above (GPIO or
    // PCA9685), with 0/1 mapped to 0 %/100 %. Unlike every other mode here,
    // it must NOT clear the outputs on entry or on exit -- see the
    // in_io_daemon_mode comment above.
    if (io_port > 0) {
        in_io_daemon_mode = 1;
        if (signal(SIGTERM, signal_handler) == SIG_ERR) { exit(EXIT_FAILURE); }
        if (signal(SIGINT,  signal_handler) == SIG_ERR) { exit(EXIT_FAILURE); }
        run_io_daemon(io_port, use_pwm);
        if (use_pwm) pwm_stop(); else gpio_cleanup();
        closelog();
        return 0;
    }

    if (use_pwm) pwm_all_off();
    else gpio_all_off(led_lines, 8);

    // add signal handlers
    if (signal(SIGTTOU, signal_handler) == SIG_ERR) { exit(EXIT_FAILURE); }
    if (signal(SIGTTIN, signal_handler) == SIG_ERR) { exit(EXIT_FAILURE); }
    if (signal(SIGHUP,  signal_handler) == SIG_ERR) { exit(EXIT_FAILURE); }
    if (signal(SIGTERM, signal_handler) == SIG_ERR) { exit(EXIT_FAILURE); }
    if (signal(SIGINT,  signal_handler) == SIG_ERR) { exit(EXIT_FAILURE); }

    if (optind < argc || have_explicit_files) {
    // Parameter mode: just play the given song (or the explicit files)
    	play_song(optind < argc ? argv[optind] : NULL);
    }
    else {
    // No parameter -> full menu mode

	    char choice[8];

	    while (1) {
		printf("\n=== LED + Music Sequencer ===\n");
		printf("1) Play song manually\n");
		printf("2) Receive song name via UDP JSON\n");
		printf("3) Exit\n> ");
		  printf("4) Emulate UDP from file\n");
		fflush(stdout);

		if (!fgets(choice, sizeof(choice), stdin))
		    break;
		int ch = atoi(choice);

		if (ch == 1) {
		    char base[MAX_SONG_NAME];
		    printf("Enter song base name (without .wav/.txt): ");
		    fflush(stdout);
		    if (!fgets(base, sizeof(base), stdin))
			continue;
		    base[strcspn(base, "\n")] = 0;
		    if (base[0] == '\0') {
			printf("Empty name, returning to menu.\n");
			continue;
		    }
		    play_song(base);

		} else if (ch == 2) {
		    char base[MAX_SONG_NAME];
		    if (receive_udp_song(base, sizeof(base)) == 0) {
			printf("UDP provided song: '%s'\n", base);
			printf("Play this song? (y/n): ");
			fflush(stdout);
			char ans[8];
			if (fgets(ans, sizeof(ans), stdin)) {
			    if (ans[0] == 'y' || ans[0] == 'Y')
				play_song(base);
			    else
				printf("Canceled, returning to menu.\n");
			}
		    } else {
			printf("No valid UDP song received (timeout or error).\n");
		    }

		} else if (ch == 3) {
		    printf("Exiting program.\n");
		    break;
		  } else if (ch == 4) {
			emulate_udp_from_file("udp_emulation.json");
		} else {
		    printf("Invalid choice. Try again.\n");
		}
	    }

    }

    // Only turn off LEDs if auto_off mode is enabled (-o flag)
    if (auto_off) {
        if (use_pwm) pwm_all_off();
        else gpio_all_off(led_lines, 8);
    }

    if (use_pwm) pwm_stop();
    else gpio_cleanup();
    printf("GPIO cleaned up. Goodbye.\n");

    closelog();

    return 0;
}
