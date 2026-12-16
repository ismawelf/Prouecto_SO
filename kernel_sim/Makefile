CXX = g++
CXXFLAGS = -std=c++17 -Wall -Wextra -pthread
TARGET = kernel_sim

# Detección automática de Qt6Widgets (se puede desactivar con: make USE_GUI=0 o make nogui)
HAS_QT6 := $(shell pkg-config --exists Qt6Widgets 2>/dev/null && echo 1 || echo 0)
USE_GUI ?= $(HAS_QT6)

OBJS = main.o scheduler.o cli.o mmu.o
LDFLAGS = -pthread

ifeq ($(USE_GUI),1)
    CXXFLAGS += -DENABLE_GUI -fPIC $(shell pkg-config --cflags Qt6Widgets)
    LDFLAGS += $(shell pkg-config --libs Qt6Widgets)
    OBJS += gui.o
endif

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CXX) $(CXXFLAGS) -o $(TARGET) $(OBJS) $(LDFLAGS)

main.o: main.cpp system_state.h pcb.h mmu.h scheduler.h cli.h gui.h
	$(CXX) $(CXXFLAGS) -c main.cpp

scheduler.o: scheduler.cpp scheduler.h system_state.h pcb.h mmu.h
	$(CXX) $(CXXFLAGS) -c scheduler.cpp

cli.o: cli.cpp cli.h system_state.h pcb.h mmu.h
	$(CXX) $(CXXFLAGS) -c cli.cpp

mmu.o: mmu.cpp mmu.h
	$(CXX) $(CXXFLAGS) -c mmu.cpp

gui.o: gui.cpp gui.h system_state.h pcb.h mmu.h
	$(CXX) $(CXXFLAGS) -c gui.cpp

nogui:
	$(MAKE) clean
	$(MAKE) USE_GUI=0 all

clean:
	rm -f main.o scheduler.o cli.o mmu.o gui.o $(TARGET)

.PHONY: all nogui clean
