CC ?= cc
CFLAGS := -O2 -Wall
OBJS := main.o util.o

all: bin/app

bin/app: $(OBJS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -o $@ $(OBJS)

ifeq ($(DEBUG),1)
CFLAGS += -g
endif

clean:
	rm -f $(OBJS) bin/app
