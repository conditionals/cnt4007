CXX ?= c++
AR ?= ar
CPPFLAGS ?=
CXXFLAGS ?= -std=c++17 -Wall -Wextra -Wpedantic

SOURCES := main.cpp config.cpp logger.cpp server_listener.cpp neighbors.cpp file_manager.cpp peer_connection.cpp protocol.cpp stream_decoder.cpp
OBJECTS := $(SOURCES:.cpp=.o)
LIBRARY := libcnt4007.a

.PHONY: all check clean

all: peerProcess $(LIBRARY)

peerProcess: $(OBJECTS)
	$(CXX) $(LDFLAGS) -pthread $^ $(LDLIBS) -o $@

$(LIBRARY): $(filter-out main.o,$(OBJECTS))
	$(AR) rcs $@ $^

%.o: %.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -pthread -MMD -MP -c $< -o $@

check:
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -pthread -fsyntax-only $(SOURCES)

clean:
	rm -f peerProcess $(OBJECTS) $(OBJECTS:.o=.d) $(LIBRARY)

-include $(OBJECTS:.o=.d)
