#---------------------------------------------------------------------------------
# Wii U Downloader Port Makefile (WUT Toolchain)
#---------------------------------------------------------------------------------

ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>devkitPro")
endif

ifeq ($(strip $(DEVKITPPC)),)
$(error "Please set DEVKITPPC in your environment. export DEVKITPPC=<path to>devkitPPC")
endif

TARGET      := m3talun1t3d
BUILD_DIR   := build
SRC_DIR     := src
IMGUI_DIR   := third_party/imgui
PORTLIBS    := $(DEVKITPRO)/portlibs/wiiu
PPC_PORTLIBS := $(DEVKITPRO)/portlibs/ppc
WUT_ROOT    := $(DEVKITPRO)/wut

# Compiler toolchain
PREFIX      := powerpc-eabi-
CC          := $(DEVKITPPC)/bin/$(PREFIX)gcc
CXX         := $(DEVKITPPC)/bin/$(PREFIX)g++
AR          := $(DEVKITPPC)/bin/$(PREFIX)ar
OBJCOPY     := $(DEVKITPPC)/bin/$(PREFIX)objcopy
STRIP       := $(DEVKITPPC)/bin/$(PREFIX)strip
ELF2RPL     := $(DEVKITPRO)/tools/bin/elf2rpl
WUHBTOOL    := $(DEVKITPRO)/tools/bin/wuhbtool

# Architecture & compilation flags
ARCH        := -DESPRESSO -mcpu=750 -meabi -mhard-float
COMMON_FLAGS := $(ARCH) -O2 -Wall -Wextra -ffunction-sections -fdata-sections \
               -D__WIIU__ -D__WUT__ -DIMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS \
               -I$(SRC_DIR) \
               -I$(IMGUI_DIR) \
               -I$(IMGUI_DIR)/backends \
               -I$(WUT_ROOT)/include \
               -I$(PORTLIBS)/include \
               -I$(PORTLIBS)/include/SDL2 \
               -I$(PPC_PORTLIBS)/include

CFLAGS      := $(COMMON_FLAGS) -std=gnu11
CXXFLAGS    := $(COMMON_FLAGS) -std=gnu++17 -fno-rtti -fno-exceptions

LDFLAGS     := $(ARCH) -specs=$(WUT_ROOT)/share/wut.specs -Wl,--gc-sections \
               -L$(WUT_ROOT)/lib \
               -L$(PORTLIBS)/lib \
               -L$(PPC_PORTLIBS)/lib \
               -Wl,--start-group -lSDL2 -lcurl -lmbedtls -lmbedcrypto -lmbedx509 -lbrotlidec -lbrotlicommon -lz -lwut -lm -Wl,--end-group

# Source and Object files
C_SRCS      := $(wildcard $(SRC_DIR)/*.c)
CPP_SRCS    := $(wildcard $(SRC_DIR)/*.cpp)
IMGUI_SRCS  := $(IMGUI_DIR)/imgui.cpp \
               $(IMGUI_DIR)/imgui_demo.cpp \
               $(IMGUI_DIR)/imgui_draw.cpp \
               $(IMGUI_DIR)/imgui_tables.cpp \
               $(IMGUI_DIR)/imgui_widgets.cpp \
               $(IMGUI_DIR)/backends/imgui_impl_sdl2.cpp \
               $(IMGUI_DIR)/backends/imgui_impl_sdlrenderer2.cpp

OBJS        := $(patsubst $(SRC_DIR)/%.c, $(BUILD_DIR)/%.o, $(C_SRCS)) \
               $(patsubst $(SRC_DIR)/%.cpp, $(BUILD_DIR)/%.o, $(CPP_SRCS)) \
               $(patsubst $(IMGUI_DIR)/%.cpp, $(BUILD_DIR)/imgui/%.o, $(IMGUI_SRCS))

# Outputs
OUTPUT_ELF  := $(BUILD_DIR)/$(TARGET).elf
OUTPUT_RPX  := $(TARGET).rpx
OUTPUT_WUHB := $(TARGET).wuhb

#---------------------------------------------------------------------------------
all: $(OUTPUT_RPX) $(OUTPUT_WUHB)

$(BUILD_DIR):
	@mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/%.o: $(SRC_DIR)/%.c | $(BUILD_DIR)
	@echo "  CC    $<"
	@$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: $(SRC_DIR)/%.cpp | $(BUILD_DIR)
	@echo "  CXX   $<"
	@$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD_DIR)/imgui/%.o: $(IMGUI_DIR)/%.cpp
	@mkdir -p $(dir $@)
	@echo "  CXX   $<"
	@$(CXX) $(CXXFLAGS) -c $< -o $@

$(OUTPUT_ELF): $(OBJS)
	@echo "  LINK  $@"
	@$(CXX) $(OBJS) $(LDFLAGS) -o $@

$(OUTPUT_RPX): $(OUTPUT_ELF)
	@echo "  RPX   $@"
	@$(ELF2RPL) $< $@

$(OUTPUT_WUHB): $(OUTPUT_RPX)
	@echo "  WUHB  $@"
	@EXTRA_ARGS="--name=m3talun1t3d --short-name=m3talun1t3d --author=m3talun1t3d"; \
	if [ -f "meta/icon.png" ]; then EXTRA_ARGS="$$EXTRA_ARGS --icon=meta/icon.png"; fi; \
	if [ -f "meta/tv_image.png" ]; then EXTRA_ARGS="$$EXTRA_ARGS --tv-image=meta/tv_image.png"; fi; \
	if [ -f "meta/drc_image.png" ]; then EXTRA_ARGS="$$EXTRA_ARGS --drc-image=meta/drc_image.png"; fi; \
	$(WUHBTOOL) $(OUTPUT_RPX) $@ $$EXTRA_ARGS

clean:
	@echo "  CLEAN"
	@rm -rf $(BUILD_DIR) $(OUTPUT_RPX) $(OUTPUT_WUHB)

.PHONY: all clean
