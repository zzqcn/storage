
PKG_CONFIG = pkg-config
CC = gcc
CFLAGS = -std=c11 -Wall -Wextra
LDFLAGS =
BUILD ?= release

CFLAGS += $(shell $(PKG_CONFIG) --cflags libhs)
LDLIBS += $(shell $(PKG_CONFIG) --libs libhs)


ifeq ($(BUILD), debug)
	CFLAGS += -O0 -g -DDEBUG
else
	CFLAGS += -O2 -DNDEBUG
endif

SRCS = mpm.c hand.c main.c
OBJS = $(patsubst %.c, %.o,$(SRCS))
TARGET = match

default: all

all: $(TARGET)

debug:
	$(MAKE) BUILD=debug

release:
	$(MAKE) BUILD=release

$(TARGET): $(OBJS)
	$(CC) $^ -o $@ $(LDFLAGS) $(LDLIBS)

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -rf $(OBJS) $(TARGET)
