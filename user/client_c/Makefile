CC       = gcc
CFLAGS   = -O2 -Wall -Wextra -std=c99 -finput-charset=UTF-8 -fexec-charset=UTF-8 -Iinclude
BUILD    = build
CORE_SRC = src/platform.c src/sha256.c src/uav_protocol.c src/uav_client.c
WEB_SRC  = src/web_main.c
TEST_SRC = tests/test_c_core.c
HEADERS  = include/platform.h include/sha256.h include/uav_protocol.h include/uav_client.h

ifeq ($(OS),Windows_NT)
  MKDIR_CMD   = if not exist $(BUILD) mkdir $(BUILD)
  RM_CMD      = if exist $(BUILD) rmdir /s /q $(BUILD)
  WEB_BIN     = $(BUILD)/uav_gcs_web.exe
  TEST_BIN    = $(BUILD)/test_c_core.exe
  RUN_TEST    = $(BUILD)\test_c_core.exe
  EXE_FLAGS   = -static-libgcc
  LDFLAGS     = -lws2_32 -lm
else
  MKDIR_CMD   = mkdir -p $(BUILD)
  RM_CMD      = rm -rf $(BUILD)
  WEB_BIN     = $(BUILD)/uav_gcs_web
  TEST_BIN    = $(BUILD)/test_c_core
  RUN_TEST    = ./$(BUILD)/test_c_core
  EXE_FLAGS   =
  LDFLAGS     = -lpthread -lm
endif

ifeq ($(USE_OPENSSL),1)
  CFLAGS  += -DUAV_USE_OPENSSL
  LDFLAGS += -lcrypto
endif

.PHONY: all web test clean

all: $(WEB_BIN) $(TEST_BIN)

web: $(WEB_BIN)

$(WEB_BIN): $(CORE_SRC) $(WEB_SRC) $(HEADERS)
	$(MKDIR_CMD)
	$(CC) $(CFLAGS) $(EXE_FLAGS) $(CORE_SRC) $(WEB_SRC) -o $(WEB_BIN) $(LDFLAGS)

$(TEST_BIN): $(CORE_SRC) $(TEST_SRC) $(HEADERS)
	$(MKDIR_CMD)
	$(CC) $(CFLAGS) $(EXE_FLAGS) $(CORE_SRC) $(TEST_SRC) -o $(TEST_BIN) $(LDFLAGS)

test: $(TEST_BIN) $(WEB_BIN)
	$(RUN_TEST)

clean:
	$(RM_CMD)
