CXX    ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra

all: sender receiver

sender: sender.cpp protocol.hpp
	$(CXX) $(CXXFLAGS) -o sender sender.cpp -lpthread

receiver: receiver.cpp protocol.hpp
	$(CXX) $(CXXFLAGS) -o receiver receiver.cpp -lpthread

clean:
	rm -f sender receiver
