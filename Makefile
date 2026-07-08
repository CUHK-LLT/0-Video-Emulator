CC ?= gcc
CFLAGS ?= -O2 -g -std=c11 -Wall -Wextra -Wpedantic
LDFLAGS ?=
LDLIBS ?= -lm -lpthread

PKG_CONFIG ?= pkg-config
AV_DEPS := libavformat libavcodec libavutil libswscale
AOM_CFLAGS := $(shell $(PKG_CONFIG) --cflags aom 2>/dev/null)
AOM_LIBS := $(shell $(PKG_CONFIG) --libs aom 2>/dev/null)
AV_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(AV_DEPS) 2>/dev/null)
AV_LIBS := $(shell $(PKG_CONFIG) --libs $(AV_DEPS) 2>/dev/null)
SDL_CFLAGS := $(shell $(PKG_CONFIG) --cflags sdl2 2>/dev/null)
SDL_LIBS := $(shell $(PKG_CONFIG) --libs sdl2 2>/dev/null)

ifeq ($(SDL_LIBS),)
$(error receiver requires libsdl2-dev. Install with: sudo apt install libsdl2-dev)
endif

SENDER_DIR := AV1_SENDER
RECEIVER_DIR := AV1_RECEIVER
RELAY_DIR := AV1_RELAY
UTIL_DIR := Util
BIN_DIR := bin

SENDER_RATE_SRCS := $(SENDER_DIR)/rate_estimator.c $(SENDER_DIR)/estimator_fix.c \
$(SENDER_DIR)/estimator_naive_ewma.c $(SENDER_DIR)/estimator_camel.c $(SENDER_DIR)/estimator_gcc_REMB.c
SENDER_VIDEO_SRCS := $(SENDER_DIR)/video_source.c $(SENDER_DIR)/av1_encoder.c
RECEIVER_VIDEO_SRCS := $(RECEIVER_DIR)/av1_decoder.c $(RECEIVER_DIR)/frame_reasm.c
RECEIVER_FRAME_SRCS := $(RECEIVER_DIR)/frame_rgb.c $(RECEIVER_DIR)/frame_display.c
UTIL_HEADERS := $(UTIL_DIR)/proto.h

TARGETS := $(BIN_DIR)/sender $(BIN_DIR)/receiver $(BIN_DIR)/relay

.PHONY: all clean

all: $(TARGETS)

$(BIN_DIR):
	mkdir -p $(BIN_DIR)

$(BIN_DIR)/sender: $(SENDER_DIR)/sender.c $(SENDER_RATE_SRCS) $(SENDER_VIDEO_SRCS) \
$(UTIL_HEADERS) $(SENDER_DIR)/rate_estimator.h $(SENDER_DIR)/estimator_fix.h \
$(SENDER_DIR)/estimator_naive_ewma.h $(SENDER_DIR)/estimator_camel.h $(SENDER_DIR)/estimator_gcc_REMB.h \
$(SENDER_DIR)/video_source.h $(SENDER_DIR)/av1_encoder.h | $(BIN_DIR)
	$(CC) $(CFLAGS) -I$(UTIL_DIR) $(AV_CFLAGS) $(AOM_CFLAGS) $(LDFLAGS) -o $@ $(SENDER_DIR)/sender.c \
$(SENDER_RATE_SRCS) $(SENDER_VIDEO_SRCS) $(LDLIBS) $(AV_LIBS) $(AOM_LIBS)

$(BIN_DIR)/receiver: $(RECEIVER_DIR)/receiver.c $(RECEIVER_VIDEO_SRCS) $(RECEIVER_FRAME_SRCS) \
$(UTIL_HEADERS) $(RECEIVER_DIR)/av1_decoder.h $(RECEIVER_DIR)/frame_reasm.h \
$(RECEIVER_DIR)/frame_yuv.h $(RECEIVER_DIR)/frame_rgb.h $(RECEIVER_DIR)/frame_display.h | $(BIN_DIR)
	$(CC) $(CFLAGS) -I$(RECEIVER_DIR) -I$(UTIL_DIR) $(AV_CFLAGS) $(AOM_CFLAGS) $(SDL_CFLAGS) \
$(LDFLAGS) -o $@ $(RECEIVER_DIR)/receiver.c $(RECEIVER_VIDEO_SRCS) $(RECEIVER_FRAME_SRCS) \
$(LDLIBS) $(AV_LIBS) $(AOM_LIBS) $(SDL_LIBS)

$(BIN_DIR)/relay: $(RELAY_DIR)/relay.c $(UTIL_HEADERS) | $(BIN_DIR)
	$(CC) $(CFLAGS) -I$(UTIL_DIR) $(LDFLAGS) -o $@ $(RELAY_DIR)/relay.c $(LDLIBS)

clean:
	rm -rf $(BIN_DIR)
