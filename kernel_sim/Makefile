CXX = g++
CXXFLAGS = -std=c++17 -Wall -Wextra -pthread
TARGET = kernel_sim
OBJS = main.o scheduler.o cli.o

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CXX) $(CXXFLAGS) -o $(TARGET) $(OBJS)

main.o: main.cpp system_state.h scheduler.h cli.h
	$(CXX) $(CXXFLAGS) -c main.cpp

scheduler.o: scheduler.cpp scheduler.h system_state.h pcb.h
	$(CXX) $(CXXFLAGS) -c scheduler.cpp

cli.o: cli.cpp cli.h system_state.h pcb.h
	$(CXX) $(CXXFLAGS) -c cli.cpp

clean:
	rm -f $(OBJS) $(TARGET)

.PHONY: all clean
