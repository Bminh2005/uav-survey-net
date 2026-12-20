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

# Hawkeye desktop-v0.5.0 (4b16053580f7b20763332952d68a6000857f88af).
# Run against its source checkout; this never builds or flashes ESP32 firmware.
HAWKEYE_DIR ?= /opt/px4/Hawkeye
HAWKEYE_PATCH := $(abspath hawkeye-ground.patch)

hawkeye-patch:
	@if git -C "$(HAWKEYE_DIR)" apply --reverse --check "$(HAWKEYE_PATCH)" >/dev/null 2>&1; then \
		echo "Hawkeye ground fix already applied"; \
	else \
		git -C "$(HAWKEYE_DIR)" apply --check "$(HAWKEYE_PATCH)" && \
		git -C "$(HAWKEYE_DIR)" apply "$(HAWKEYE_PATCH)"; \
	fi

hawkeye-build: hawkeye-patch
	cmake -S "$(HAWKEYE_DIR)" -B "$(HAWKEYE_DIR)/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr/local
	cmake --build "$(HAWKEYE_DIR)/build" -j2

hawkeye-install: hawkeye-build
	cmake --install "$(HAWKEYE_DIR)/build"

.PHONY: hawkeye-patch hawkeye-build hawkeye-install
