# qnx-mesh-bridge — Bridgewise Mesh QNX Host Utility
#
# Build with: make
# Test with:  make test
# Clean with: make clean
#
# Requires OpenSSL 3.x development headers and libraries.
# On Debian/Ubuntu: sudo apt install libssl-dev
# On QNX SDP 8.0: OpenSSL is included in the toolchain.

CC      ?= gcc
CFLAGS  ?= -Wall -Wextra -O2 -std=c11
LDFLAGS ?=
INCLUDES = -Iinclude

# OpenSSL
LDFLAGS += -lssl -lcrypto

# Source files
SRCS = src/mesh_frame.c \
       src/mesh_crypto.c \
       src/mesh_transport.c \
       src/mesh_sensor.c \
       src/main.c

OBJS = $(SRCS:.c=.o)
TARGET = qnx-mesh-bridge

# Test sources
TEST_SRCS = src/mesh_frame.c \
            src/mesh_crypto.c \
            src/mesh_transport.c \
            src/mesh_sensor.c \
            tests/test_frame.c

TEST_OBJS = $(TEST_SRCS:.c=.o)
TEST_TARGET = test_frame

.PHONY: all clean test

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

src/%.o: src/%.c
	$(CC) $(CFLAGS) $(INCLUDES) -c -o $@ $<

tests/%.o: tests/%.c
	$(CC) $(CFLAGS) $(INCLUDES) -c -o $@ $<

test: $(TEST_TARGET)
	./$(TEST_TARGET)

$(TEST_TARGET): $(TEST_OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

clean:
	rm -f $(OBJS) $(TEST_OBJS) $(TARGET) $(TEST_TARGET)