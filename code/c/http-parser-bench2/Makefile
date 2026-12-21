PKG_CONFIG = pkg-config
CC = gcc
CFLAGS = -std=c11 -Wall -Wextra
LDFLAGS =
BUILD ?= release

# llhttp 源码根目录
LLHTTP_DIR ?= llhttp
LLHTTP_INC = -I$(LLHTTP_DIR)/include
# picohttpparser 源码根目录
PICO_DIR ?= picohttpparser
PICO_INC = -I$(PICO_DIR)

CFLAGS += $(LLHTTP_INC) $(PICO_INC)
CFLAGS += $(shell $(PKG_CONFIG) --cflags libhs)
LDLIBS += $(shell $(PKG_CONFIG) --libs libhs)

ifeq ($(BUILD), debug)
	OPT = -O0 -g -DDEBUG
else
	OPT = -O2 -DNDEBUG
endif

CFLAGS += $(OPT)

# llhttp 生成代码用宽松选项（同一优化级别，但不加 -std=c11 -Wall）
LLHTTP_CFLAGS = $(OPT) $(LLHTTP_INC)
PICO_CFLAGS = $(OPT) $(PICO_INC)

SRCS = mpm.c hand.c hand_v2.c hand_v3_sse2.c l2http.c pico.c main.c
OBJS = $(patsubst %.c, %.o,$(SRCS))
LLHTTP_OBJS = llhttp.o http.o api.o llhttp_sse42.o
PICO_OBJS = picohttpparser.o
TARGET = match

default: all

all: $(TARGET)

debug:
	$(MAKE) BUILD=debug

release:
	$(MAKE) BUILD=release

$(TARGET): $(OBJS) $(LLHTTP_OBJS) $(PICO_OBJS)
	$(CC) $^ -o $@ $(LDFLAGS) $(LDLIBS)

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

llhttp.o: $(LLHTTP_DIR)/src/llhttp.c
	$(CC) $(LLHTTP_CFLAGS) -c $< -o $@

http.o: $(LLHTTP_DIR)/src/http.c
	$(CC) $(LLHTTP_CFLAGS) -c $< -o $@

api.o: $(LLHTTP_DIR)/src/api.c
	$(CC) $(LLHTTP_CFLAGS) -DLLHTTP_SSE42_DISPATCH -c $< -o $@

llhttp_sse42.o: $(LLHTTP_DIR)/src/llhttp_sse42.c
	$(CC) $(LLHTTP_CFLAGS) -msse4.2 -c $< -o $@

picohttpparser.o: $(PICO_DIR)/picohttpparser.c
	$(CC) $(PICO_CFLAGS) -msse4.2 -c $< -o $@

clean:
	rm -rf $(OBJS) $(LLHTTP_OBJS) $(PICO_OBJS) $(TARGET)
