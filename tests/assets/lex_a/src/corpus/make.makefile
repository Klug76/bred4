# Sample makefile
CC ?= cc
CFLAGS := -O2 -Wall
SRCS := $(wildcard src/*.c)
OBJS := $(SRCS:.c=.o)

.PHONY: all clean install

all: bin/app

bin/app: $(OBJS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -o $@ $(OBJS)

%.o: %.c src/config.h
	$(CC) $(CFLAGS) -c -o $@ $<

ifeq ($(DEBUG),1)
CFLAGS += -g -O0
else
CFLAGS += -DNDEBUG
endif

define run_help
	@echo "targets: all clean install"
endef

help:
	$(run_help)

clean:
	rm -f $(OBJS) bin/app

install: all
	install -m 755 bin/app $(PREFIX)/bin
