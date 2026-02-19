FLASCHEN_TASCHEN_API_DIR=../../api

# NDI headers — adjust if installed elsewhere
NDI_INCLUDE ?= /home/pi/NDI\ SDK\ for\ Linux

LOCAL_LIB_DIR := ./lib

CC      := gcc
CXX     := g++

CFLAGS  := -Wall -O3 -I$(FLASCHEN_TASCHEN_API_DIR)/include -I$(NDI_INCLUDE)/include -I.
CXXFLAGS:= -Wall -O3 -I$(FLASCHEN_TASCHEN_API_DIR)/include -I$(NDI_INCLUDE)/include -I.

LDFLAGS := -L$(FLASCHEN_TASCHEN_API_DIR)/lib \
           -L$(LOCAL_LIB_DIR) \
		   -lftclient -lndi \
		   -Wl,-rpath,'$$ORIGIN/lib'

FTLIB=$(FLASCHEN_TASCHEN_API_DIR)/lib/libftclient.a

TARGET = send-ndi
SRCS = send-ndi.cc ndi_receiver.c frame_convert.c

OBJS := $(SRCS:.cc=.o)
OBJS := $(OBJS:.c=.o)

all: $(TARGET)

$(TARGET): $(SRCS) $(FTLIB)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)

# Compile C++ sources
%.o: %.cc
	$(CXX) $(CXXFLAGS) -c $< -o $@

# Compile C sources
%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

$(FTLIB) :
	make -C $(FLASCHEN_TASCHEN_API_DIR)/lib

clean:
	rm -f $(OBJS) $(TARGET)

.PHONY: all clean
