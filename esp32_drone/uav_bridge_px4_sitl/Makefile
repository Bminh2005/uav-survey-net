# Compiler
CC := gcc

# ---- MAVLINK_INC: ĐẶT TRƯỚC MỌI BIẾN DÙNG NÓ ----
# Đường dẫn gốc của c_library_v2 (thư mục chứa common/ và mavlink_types.h)
MAVLINK_INC ?= /home/binhminh/mavlink/c_library_v2

# CFLAGS — giờ $(MAVLINK_INC) đã có giá trị
CFLAGS := -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -O2 -g \
          -Iinclude -I$(MAVLINK_INC) \
          -Wno-address-of-packed-member

LDLIBS := -lcrypto

SRC    := $(wildcard src/*.c)
OBJ    := $(SRC:.c=.o)
TARGET := uav_bridge

all: $(TARGET)

$(TARGET): $(OBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(OBJ) $(TARGET)

.PHONY: all clean