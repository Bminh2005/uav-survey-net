# Compiler
CC := gcc

# ---- MAVLINK_INC: ĐẶT TRƯỚC MỌI BIẾN DÙNG NÓ ----
# Đường dẫn gốc của c_library_v2 (thư mục chứa common/ và mavlink_types.h)
MAVLINK_INC ?= $(HOME)/.cache/uav-mavlink-v2

# CFLAGS — giờ $(MAVLINK_INC) đã có giá trị
CFLAGS := -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -O2 -g \
          -Iinclude -I$(MAVLINK_INC) \
          -Wno-address-of-packed-member

LDLIBS := -lcrypto

SRC    := $(wildcard src/*.c)
OBJ    := $(patsubst src/%.c,build/%.o,$(SRC))
TARGET := build/uav_bridge

all: $(TARGET)

$(TARGET): $(OBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

build/%.o: src/%.c
	mkdir -p build
	$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<

-include $(OBJ:.o=.d)

run: all
	./$(TARGET)

clean:
	rm -f $(OBJ) $(OBJ:.o=.d) $(TARGET)

.PHONY: all run clean
