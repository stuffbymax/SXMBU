
CC = gcc

TARGET = xmb-shell
SRC = xmb-shell.c

PKGS = gtk+-3.0 garcon-1

CFLAGS += -Wall -Wextra -O2 $(shell pkg-config --cflags $(PKGS))
LDLIBS += $(shell pkg-config --libs $(PKGS)) -lm

.PHONY: all clean login

all: $(TARGET) login

$(TARGET): $(SRC) login/xmb-draw.h
	$(CC) $(CFLAGS) $(SRC) -o $(TARGET) $(LDLIBS)

login: login/sgbu-dm login/sgbu-greeter

login/sgbu-dm: login/sgbu-dm.c
	$(CC) -O2 -Wall -Wextra $(shell pkg-config --cflags glib-2.0) $< -o $@ $(shell pkg-config --libs glib-2.0) -lpam

login/sgbu-greeter: login/sgbu-greeter.c login/xmb-draw.h
	$(CC) -O2 -Wall -Wextra -Ilogin $(shell pkg-config --cflags gtk+-3.0) login/sgbu-greeter.c -o $@ $(shell pkg-config --libs gtk+-3.0) -lm

clean:
	rm -f $(TARGET) login/sgbu-dm login/sgbu-greeter

