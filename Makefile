CXX      ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
INCLUDES  = -Iinclude -Isrc
LDFLAGS  ?= -pthread
TARGET    = anti7ocr
SRCS      = $(wildcard src/*.cpp)
OBJS      = $(SRCS:.cpp=.o)

.PHONY: all clean test install

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CXX) $(CXXFLAGS) $(OBJS) -o $@ $(LDFLAGS)

%.o: %.cpp src/anti7ocr.hpp
	$(CXX) $(CXXFLAGS) $(INCLUDES) -c $< -o $@

install: $(TARGET)
	install -m 0755 $(TARGET) /usr/local/bin/anti7ocr

test: $(TARGET)
	bash scripts/smoke.sh

clean:
	rm -f $(OBJS) $(TARGET)
