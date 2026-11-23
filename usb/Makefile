CXX ?= g++
CXXFLAGS ?= -O2 -g
CXXFLAGS += -std=c++17 -Wall -Wextra -Wpedantic
CPPFLAGS ?=
LDFLAGS ?=
LDLIBS ?= -lutil -pthread

BUILD_DIR ?= ../build/usb
SOURCES := mock_serial.cpp ch340_mock.cpp cp2102_mock.cpp pl2303_mock.cpp \
           ftdi232_mock.cpp ch9102x_mock.cpp
OBJECTS := $(SOURCES:%.cpp=$(BUILD_DIR)/%.o)
TARGET := $(BUILD_DIR)/mock_serial

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(OBJECTS)
	$(CXX) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD_DIR)/%.o: %.cpp mock_backend.hpp raw_gadget_usb_serial.hpp
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c -o $@ $<

clean:
	rm -rf $(BUILD_DIR)
