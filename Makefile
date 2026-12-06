CC = gcc
CFLAGS = -O2 -Wall -Wextra -std=c11

UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Darwin)
	SHARED_EXT = dylib
	SHARED_FLAGS = -dynamiclib -fPIC
else
	SHARED_EXT = so
	SHARED_FLAGS = -shared -fPIC
endif

LIB_TARGET = libquadchess.$(SHARED_EXT)
TERM_TARGET = quadchess_term

all: $(LIB_TARGET) $(TERM_TARGET)

$(LIB_TARGET): quadchess.c quadchess.h
	$(CC) $(CFLAGS) $(SHARED_FLAGS) quadchess.c -o $(LIB_TARGET)

$(TERM_TARGET): terminal_ui.c quadchess.c quadchess.h
	$(CC) $(CFLAGS) terminal_ui.c quadchess.c -o $(TERM_TARGET)

clean:
	rm -f $(LIB_TARGET) $(TERM_TARGET)

.PHONY: all clean
