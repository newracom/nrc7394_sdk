
CC ?= gcc

#########################################################

APP := raspi-atcmd-cli

SRCS := \
	raspi-spi.c \
	raspi-uart.c \
	raspi-eirq.c \
	raspi-hif.c \
	nrc-hspi.c \
	nrc-atcmd.c \
	nrc-iperf.c \
	main.c

CFLAGS += -pthread -Wall -Wno-unused-function
LDFLAGS += -lpthread -lz

# VERSION: written by setup_package.sh into an SDK package (SDK_VERSION=, ATCMD_VERSION=).
# With it, "raspi-atcmd-cli --version" prints the SDK and ATCMD versions too.
VERSION_FILE := $(wildcard VERSION)
ifneq ($(VERSION_FILE),)
SDK_VERSION := $(shell sed -n 's/^SDK_VERSION=//p' VERSION)
ATCMD_VERSION := $(shell sed -n 's/^ATCMD_VERSION=//p' VERSION)
ifneq ($(SDK_VERSION),)
CFLAGS += -DSDK_VERSION=\"$(SDK_VERSION)\"
endif
ifneq ($(ATCMD_VERSION),)
CFLAGS += -DATCMD_VERSION=\"$(ATCMD_VERSION)\"
endif
endif

#########################################################

all: $(APP)

$(APP): $(SRCS) $(VERSION_FILE)
	$(CC) -g -o $@ $(SRCS) $(CFLAGS) $(LDFLAGS)

clean:
	@rm -vf $(APP)


