WARN_FLAGS := -Wall -Wextra -Werror
ZLIB_STATIC := $(STAGING_DIR)/usr/lib/libz.a
SDL_CFLAGS := $(shell $(STAGING_DIR)/usr/bin/sdl-config --cflags 2>/dev/null || echo -I$(STAGING_DIR)/usr/include)
SDL_LIBS   := $(shell $(STAGING_DIR)/usr/bin/sdl-config --libs 2>/dev/null || echo -lSDL)

all: fbrec ui_toast

fbrec: fbrec.c frec_format.h
	$(CC) $(CFLAGS) $(WARN_FLAGS) -I$(STAGING_DIR)/usr/include fbrec.c -o fbrec $(ZLIB_STATIC) -lrt
	$(STRIP) fbrec

ui_toast: ui_toast.c
	$(CC) $(CFLAGS) $(WARN_FLAGS) $(SDL_CFLAGS) ui_toast.c -o ui_toast -L$(STAGING_DIR)/usr/lib $(SDL_LIBS)
	$(STRIP) ui_toast

clean:
	rm -f fbrec ui_toast
