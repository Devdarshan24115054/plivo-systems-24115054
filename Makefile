# Plivo Systems Assignment - Makefile
# Roll No: 24115054

CXX ?= g++
CXXFLAGS ?= -O2 -Wall -Wextra -std=c++17

all: sender receiver

sender: src/sender.cpp
	$(CXX) $(CXXFLAGS) -o sender src/sender.cpp

receiver: src/receiver.cpp
	$(CXX) $(CXXFLAGS) -o receiver src/receiver.cpp

clean:
	rm -f sender receiver

.PHONY: all clean
