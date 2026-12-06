CC = gcc
PYTHON ?= python3
CFLAGS ?= -std=c11 -Wall -Wextra -O2 -pthread -Iinclude
LDLIBS = -pthread -lcrypto
SOURCES = $(wildcard src/*.c)
HEADERS = $(wildcard include/*.h)
TARGET = bin/uav_server
.PHONY: all clean run test web test-web
all: $(TARGET)
$(TARGET): $(SOURCES) $(HEADERS)
	mkdir -p bin
	$(CC) $(CFLAGS) $(SOURCES) -o $@ $(LDLIBS)
run: all
	./$(TARGET) config/server.conf
web:
	$(PYTHON) web_gateway.py --config config/server.conf
test-web: all
	$(PYTHON) tests/test_web_gateway.py
test: all
	python3 tests/test_protocol.py
	python3 tests/test_server.py
	python3 tests/test_backpressure.py
	python3 tests/test_sim.py
clean:
	rm -f $(TARGET)
