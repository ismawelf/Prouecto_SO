CXX = g++
CXXFLAGS = -std=c++17 -Wall -Wextra -pthread
TARGET = kernel_sim
OBJS = main.o scheduler.o cli.o mmu.o

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CXX) $(CXXFLAGS) -o $(TARGET) $(OBJS)

main.o: main.cpp system_state.h scheduler.h cli.h mmu.h
	$(CXX) $(CXXFLAGS) -c main.cpp

scheduler.o: scheduler.cpp scheduler.h system_state.h pcb.h mmu.h
	$(CXX) $(CXXFLAGS) -c scheduler.cpp

cli.o: cli.cpp cli.h system_state.h pcb.h mmu.h
	$(CXX) $(CXXFLAGS) -c cli.cpp

mmu.o: mmu.cpp mmu.h
	$(CXX) $(CXXFLAGS) -c mmu.cpp

clean:
	rm -f $(OBJS) $(TARGET)

.PHONY: all clean
