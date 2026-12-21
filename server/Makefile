CC = gcc
PYTHON ?= python3
CFLAGS ?= -std=c11 -Wall -Wextra -O2 -pthread -Iinclude
LDLIBS = -pthread -lcrypto
SOURCES = $(wildcard src/*.c)
HEADERS = $(wildcard include/*.h)
TARGET = bin/uav_server
.PHONY: all clean run web
all: $(TARGET)
$(TARGET): $(SOURCES) $(HEADERS)
	mkdir -p bin
	$(CC) $(CFLAGS) $(SOURCES) -o $@ $(LDLIBS)
run: all
	./$(TARGET) config/server.conf
web:
	$(PYTHON) web_gateway.py --config config/server.conf
clean:
	rm -f $(TARGET)
