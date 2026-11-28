# bili-rg-ds-plus —— 原生双屏壳（RG DS Plus）
# 依赖 ../third_party/prefix（与 bili_music / bili_manga 共用）

PREFIX  ?= ../third_party/prefix
CXX     ?= g++
CC      ?= gcc
BUILD   ?= build
TARGET  ?= $(BUILD)/bili-rg-ds-plus

SRC_DIR := src
SRCS := core.cpp http.cpp platform.cpp wlview.cpp xdg-shell-protocol.c \
        ui.cpp ui_kit.cpp mock.cpp app.cpp danmaku.cpp main.cpp bili_api.cpp qrcodegen.cpp data.cpp playurl.cpp video.cpp volume.cpp ime.cpp quality.cpp live.cpp
OBJS := $(patsubst %.c,$(BUILD)/obj/%.o,$(patsubst %.cpp,$(BUILD)/obj/%.o,$(SRCS)))

CXXFLAGS ?= -O2 -g -std=c++17 -Wall -Wextra -Wno-unused-parameter -D_REENTRANT -MMD -MP
INCS := -I$(SRC_DIR) -I$(SRC_DIR)/third_party -I$(PREFIX)/include -I$(PREFIX)/include/SDL2 -I$(PREFIX)/include/freetype2
LIBS := -L$(PREFIX)/lib -lSDL2_ttf -lSDL2 -lfreetype -lxkbcommon -lwayland-client -lwayland-cursor -lwayland-egl -lwayland-util -lffi -lssl -lcrypto -lz -lm -ldl -lpthread

STATIC ?= 0
ifeq ($(STATIC),1)
  LIBS += -static
endif

.PHONY: all clean run static package shot
all: $(TARGET)

$(TARGET): $(OBJS) | $(BUILD)
	$(CXX) $(OBJS) $(LIBS) -no-pie -rdynamic -o $@
	@echo "built $@"

$(BUILD)/obj/%.o: $(SRC_DIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) -O2 $(INCS) -MMD -MP -c $< -o $@

$(BUILD)/obj/%.o: $(SRC_DIR)/%.cpp | $(BUILD)/obj
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(EXTRA_CXXFLAGS) $(INCS) -c $< -o $@

$(BUILD) $(BUILD)/obj:
	mkdir -p $@

static:
	$(MAKE) STATIC=1 TARGET=$(BUILD)/bili-rg-ds-plus-static
	cp -f $(BUILD)/bili-rg-ds-plus-static $(BUILD)/bili-rg-ds-plus-static.dbg
	strip -s $(BUILD)/bili-rg-ds-plus-static

package: static
	@sh ./package.sh

shot: $(TARGET)
	SDL_VIDEODRIVER=dummy BILIRGDS_ROOT=$(CURDIR) $(TARGET) --shot $(BUILD)/shot.bmp

run: $(TARGET)
	BILIRGDS_ROOT=$(CURDIR) $(TARGET)

-include $(OBJS:.o=.d)

clean:
	rm -rf $(BUILD) dist
