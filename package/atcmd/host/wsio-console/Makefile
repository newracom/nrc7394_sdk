#
# wsio-console: a terminal application on the host of a WSIO tree root
# (ATCMD_HSPI built with ATCMD_WSIO=y) that sends to and receives from the
# tree nodes and logs it all.
#
#   make                 build for this machine (on the Raspberry Pi: the console)
#   make test            the node message checks (no hardware)
#   make clean
#
# The AT command / HSPI layer is raspi-atcmd-cli's, built from the directory
# next to this one: keep the two directories side by side (tools/deploy.sh
# copies both).
#

CC      ?= gcc
APP     := wsio-console

CORE    := ../raspi-atcmd-cli

SRCS    := \
	src/main.c \
	src/wsio_host.c \
	src/smartconn.c

CORE_SRCS := \
	raspi-spi.c \
	raspi-uart.c \
	raspi-eirq.c \
	raspi-hif.c \
	nrc-hspi.c \
	nrc-atcmd.c

OBJDIR    := obj
OBJS      := $(SRCS:src/%.c=$(OBJDIR)/%.o)
CORE_OBJS := $(CORE_SRCS:%.c=$(OBJDIR)/core/%.o)

CFLAGS  += -O2 -g -Wall -Wno-unused-function -pthread -Isrc -I$(CORE)
LDFLAGS += -pthread

TEST_APP := tests/test-smartconn tests/test-atcmd-recv

all: $(APP)

$(APP): $(OBJS) $(CORE_OBJS)
	$(CC) -o $@ $^ $(LDFLAGS)

$(OBJDIR)/%.o: src/%.c $(wildcard src/*.h) $(CORE)/nrc-atcmd.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

$(OBJDIR)/core/%.o: $(CORE)/%.c $(wildcard $(CORE)/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

test: $(TEST_APP)
	./tests/test-smartconn
	./tests/test-atcmd-recv

tests/test-smartconn: tests/test-smartconn.c $(OBJDIR)/smartconn.o
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

# raspi-atcmd-cli's message assembly (nrc_atcmd_recv): the target's lines as the callbacks get them
tests/test-atcmd-recv: tests/test-atcmd-recv.c $(CORE_OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

clean:
	rm -rf $(APP) $(TEST_APP) $(OBJDIR)

.PHONY: all test clean
