# qnx-mesh-bridge — Bridgewise Mesh QNX Host Utility
#
# Build with: make
# Test with:  make test
# Clean with: make clean
#
# Requires OpenSSL 3.x development headers and libraries.
#   Debian/Ubuntu: sudo apt install build-essential libssl-dev
#   QNX SDP 8.0:   OpenSSL is included in the toolchain.
#
# Optional post-quantum support (ML-KEM-768 via liboqs):
#   Debian/Ubuntu: sudo apt install liboqs-dev
#   From source:   https://github.com/open-quantum-safe/liboqs
#   Build with:    make PQ=1
#
# Without PQ=1 the bridge builds and all tests pass; the post-quantum layer
# compiles to stubs and `--pq` reports that liboqs is required.

CC       ?= gcc
# -D_POSIX_C_SOURCE exposes getaddrinfo/struct addrinfo, which strict -std=c11 hides.
CFLAGS   ?= -Wall -Wextra -O2 -std=c11 -D_POSIX_C_SOURCE=200809L
LDFLAGS  ?=
INCLUDES  = -Iinclude

# OpenSSL (always required)
LDFLAGS += -lssl -lcrypto

# ---------------------------------------------------------------------
# Optional post-quantum layer
# ---------------------------------------------------------------------
PQ ?= 0
ifeq ($(PQ),1)
  CFLAGS  += -DMESH_PQ_ENABLED
  LDFLAGS += -loqs
  PQ_NOTE   = enabled (ML-KEM-768 via liboqs)
else
  PQ_NOTE   = disabled (build with PQ=1 and install liboqs to enable)
endif

# Core sources (always built)
CORE_SRCS = src/mesh_frame.c \
            src/mesh_crypto.c \
            src/mesh_transport.c \
            src/mesh_sensor.c \
            src/mesh_pq.c \
            src/mesh_node.c

# Bridge binary
SRCS = $(CORE_SRCS) src/main.c
OBJS = $(SRCS:.c=.o)
TARGET = qnx-mesh-bridge

# Protocol test suite
TEST_FRAME_SRCS = $(CORE_SRCS) tests/test_frame.c
TEST_FRAME_OBJS = $(TEST_FRAME_SRCS:.c=.o)
TEST_FRAME      = test_frame

# Post-quantum test suite
TEST_PQ_SRCS = src/mesh_pq.c tests/test_pq.c
TEST_PQ_OBJS = $(TEST_PQ_SRCS:.c=.o)
TEST_PQ      = test_pq

# Example receiver (stand-in for companion + relay + gateway + Cloud)
EXAMPLE_SRCS = $(CORE_SRCS) examples/gateway_sim.c
EXAMPLE_OBJS = $(EXAMPLE_SRCS:.c=.o)
EXAMPLE      = gateway_sim

.PHONY: all clean test test-frame test-pq example info

all: info $(TARGET)

info:
	@echo "qnx-mesh-bridge build"
	@echo "  CC       : $(CC)"
	@echo "  CFLAGS   : $(CFLAGS)"
	@echo "  PQ layer : $(PQ_NOTE)"
	@echo ""

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

src/%.o: src/%.c
	$(CC) $(CFLAGS) $(INCLUDES) -c -o $@ $<

tests/%.o: tests/%.c
	$(CC) $(CFLAGS) $(INCLUDES) -c -o $@ $<

# ---------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------
test: test-frame test-pq

test-frame: $(TEST_FRAME)
	@echo ""
	@echo "--- running protocol test suite ---"
	./$(TEST_FRAME)

test-pq: $(TEST_PQ)
	@echo ""
	@echo "--- running post-quantum test suite ---"
	./$(TEST_PQ)

$(TEST_FRAME): $(TEST_FRAME_OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

$(TEST_PQ): $(TEST_PQ_OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

clean:
	rm -f $(OBJS) $(TEST_FRAME_OBJS) $(TEST_PQ_OBJS) $(EXAMPLE_OBJS) \
	      $(TARGET) $(TEST_FRAME) $(TEST_PQ) $(EXAMPLE)

# ---------------------------------------------------------------------
# Example: end-to-end receiver
#
#   make example
#   ./gateway_sim -k cloud_private.pem -p 9876 &
#   ./qnx-mesh-bridge -k node_private.pem -R cloud_public.pem \
#                    -h 127.0.0.1 -p 9876 -i 5 -n 3
# ---------------------------------------------------------------------
example: $(EXAMPLE)

$(EXAMPLE): $(EXAMPLE_OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

examples/%.o: examples/%.c
	$(CC) $(CFLAGS) $(INCLUDES) -c -o $@ $<
