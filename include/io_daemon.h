#ifndef IO_DAEMON_H
#define IO_DAEMON_H

// Persistent direct-IO control server (sequencer -i <port>).
//
// Listens on 127.0.0.1:<port> for UDP JSON commands from the Node.js
// controller and applies them to the 8 shared light channels: the GPIO
// lines (led_lines[8]) by default, or PCA9685 channels 0..7 when the
// daemon is started in PWM mode (use_pwm=1, "1" -> 100 %). These same
// outputs drive either the decorative light show or real locomotive
// equipment (pantograph/headlights/mode) depending on external switching
// hardware -- the two never run at once, which the controller enforces by
// only running this daemon between songs.
//
// This daemon never writes to GPIO on its own initiative: it applies
// exactly the last command it received and otherwise leaves pin state
// untouched, including across daemon restarts (see gpio_read_bits) and
// on shutdown. There is no auto-release/watchdog by design -- outputs are
// latched, not momentary.
//
// Protocol (newline not required, one JSON object per UDP datagram):
//   Request  {"leds":"10110000"}   -- set all 8 lines, left-to-right ==
//                                      led_lines[0..7], '1' = driven high
//   Request  {"query":1}           -- read back current state, no change
//   Response {"ack":"ok","leds":"10110000"}   -- actual state after the op
//                                                 (read back from GPIO, or the
//                                                 last written state in PWM mode)
//   Response {"ack":"error","reason":"..."}
//
// Blocks until stop_requested is set (SIGINT/SIGTERM), checked every
// ~200ms between packets.
void run_io_daemon(int port, int use_pwm);

#endif
