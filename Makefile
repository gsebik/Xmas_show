CC = gcc
CFLAGS = -Wall -O2 -pthread
LDFLAGS = -lasound -lmpg123 -lm
INCLUDE = -Iinclude

# Platform: RPI1, RPI2, RPI3, RPI4 (default: RPI1)
PLATFORM ?= RPI4

# Enable detailed trace logging to file (disabled by default)
# Use: make ENABLE_TRACE=1 to enable full CSV logging
ENABLE_TRACE ?= 0

SRC = src/main.c \
      src/player.c \
      src/gpio.c \
      src/udp.c \
      src/io_daemon.c \
      src/setup_alsa.c \
      src/load.c \
      src/legacy_pattern.c \
      src/audio.c \
      src/log.c \
      src/cls2.c \
      src/clsframes.c \
      src/json.c \
      src/rig.c \
      src/frame_engine.c \
      src/frame_engine_hw.c \
      src/audio_clock.c \
      src/dmx.c \
      src/pca9685.c \
      src/pwm_engine.c

all: sequencer pwmtool

.PHONY: all test setcap clean deps

# The full player needs ALSA + mpg123 headers; pwmtool does not.
AUDIO_DEPS_OK := $(shell printf '#include <alsa/asoundlib.h>\n#include <mpg123.h>\n' | $(CC) -E -x c - >/dev/null 2>&1 && echo 1)

# Install the build dependencies (Debian/Raspberry Pi OS).
deps:
	sudo apt install -y libasound2-dev libmpg123-dev

DEFINES = -D$(PLATFORM)
ifeq ($(ENABLE_TRACE),1)
	DEFINES += -DENABLE_TRACE
endif

sequencer: $(SRC)
ifeq ($(AUDIO_DEPS_OK),1)
	$(CC) $(SRC) $(INCLUDE) $(CFLAGS) $(DEFINES) $(LDFLAGS) -o $@
else
	@echo "sequencer needs the ALSA and mpg123 development headers:"
	@echo "  make deps        (or: sudo apt install libasound2-dev libmpg123-dev)"
	@echo "Only the lights? 'make pwmtool' needs neither."
	@exit 1
endif

# Standalone PCA9685 bench tool: no ALSA/mpg123 needed
PWM_SRC = src/pwmtool.c src/cls2.c src/legacy_pattern.c src/pca9685.c src/pwm_engine.c src/gpio.c \
          src/clsframes.c src/json.c src/rig.c src/frame_engine.c src/frame_engine_hw.c \
          src/audio_clock.c src/dmx.c

pwmtool: $(PWM_SRC)
	$(CC) $(PWM_SRC) $(INCLUDE) $(CFLAGS) -lm -o $@

# Host unit tests (no hardware, no audio libs)
test: test/test_cls2.c test/test_frames.c test/test_frame_engine.c src/cls2.c src/clsframes.c src/json.c src/rig.c src/frame_engine.c src/legacy_pattern.c src/pca9685.c src/pwm_engine.c src/load.c
	$(CC) test/test_cls2.c src/cls2.c src/legacy_pattern.c src/pca9685.c src/pwm_engine.c src/load.c $(INCLUDE) $(CFLAGS) -lm -o test/test_cls2
	./test/test_cls2
	$(CC) test/test_frames.c src/clsframes.c src/json.c $(INCLUDE) $(CFLAGS) -o test/test_frames
	./test/test_frames
	$(CC) test/test_frame_engine.c src/clsframes.c src/json.c src/rig.c src/frame_engine.c src/dmx.c src/audio_clock.c $(INCLUDE) $(CFLAGS) -o test/test_frame_engine
	./test/test_frame_engine
	python3 docs/examples/clsf_producer.py /tmp/cls_producer.clsframes
	cmp /tmp/cls_producer.clsframes test/example.clsframes
	@echo "clsf producer: byte-identical to the reference file"

# Set capabilities for GPIO and real-time scheduling (run after build)
setcap:
	sudo setcap cap_sys_rawio,cap_sys_nice,cap_ipc_lock+ep sequencer
	sudo setcap cap_sys_rawio,cap_sys_nice,cap_ipc_lock+ep pwmtool

# Dev tool: dump evaluated brightness for cross-checking the web simulator
dump: test/cls2_dump.c src/cls2.c src/legacy_pattern.c
	$(CC) test/cls2_dump.c src/cls2.c src/legacy_pattern.c $(INCLUDE) $(CFLAGS) -o test/cls2_dump

clean:
	rm -f sequencer pwmtool test/test_cls2 test/test_frames test/test_frame_engine test/cls2_dump

# Install libmpg123 on Raspberry Pi:
#   sudo apt-get install libmpg123-dev
