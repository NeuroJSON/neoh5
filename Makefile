# NeoH5 - build the library, tools and tests
#   make            static + shared library and tools
#   make MINIZ=1    no external dependency (bundled miniz instead of zlib)
#   make test       run the test-suite (needs python3 + h5py + numpy)
CXX      ?= g++
CC       ?= gcc
AR       ?= ar
OPT      ?= -O2
CXXFLAGS += -std=c++11 $(OPT) -fPIC -fvisibility=hidden -Wall -Wextra -Iinclude -Isrc -DNEOH5_BUILD
CFLAGS   += $(OPT) -fPIC -fvisibility=hidden -DNO_LZMA -DNO_LZ4 -DNO_BLOSC2 -DNO_ZSTD -Isrc/zmat
LIBS      = -lpthread

SRC  = src/file.cpp src/dtype.cpp src/space.cpp src/group.cpp src/filters.cpp src/dataset.cpp src/virtual.cpp src/capi.cpp src/h5api.cpp
CSRC = src/zmat/zmatlib.c
ifeq ($(MINIZ),1)
  CXXFLAGS += -DNO_ZLIB
  CFLAGS   += -DNO_ZLIB -D_LARGEFILE64_SOURCE=1
  CSRC     += src/zmat/miniz.c
else
  LIBS     += -lz
endif

OBJ = $(SRC:src/%.cpp=build/%.o) $(CSRC:src/%.c=build/%.o)
TOOLS = bin/nh5ls

all: lib/libneoh5.a lib/libneoh5.so $(TOOLS)

build/%.o: src/%.cpp src/nh5.hpp src/handles.hpp include/neoh5.h include/neoh5_hdf5.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@
build/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

lib/libneoh5.a: $(OBJ)
	@mkdir -p lib
	$(AR) rcs $@ $^
lib/libneoh5.so: $(OBJ)
	@mkdir -p lib
	$(CXX) -shared -o $@ $^ $(LIBS)

bin/%: tools/%.c lib/libneoh5.a
	@mkdir -p bin
	$(CXX) $(OPT) -Iinclude -x c++ $< -x none -o $@ lib/libneoh5.a $(LIBS)

test: all
	python3 tests/run_tests.py

clean:
	rm -rf build lib bin

# source formatting; vendored miniz is left as its upstream wrote it
ASTYLE    ?= astyle
# capi.cpp and h5api.cpp keep their extern "C" bodies at column 0, which astyle 3.1 would
# indent; they are formatted by hand in the same style
PRETTYSRC := $(filter-out src/capi.cpp src/h5api.cpp,$(wildcard src/*.cpp src/*.hpp include/*.h tools/*.c)) \
             src/zmat/zmatlib.c src/zmat/zmatlib.h

pretty:
	$(ASTYLE) --style=attach --indent=spaces=4 --indent-modifiers --indent-switches --indent-preproc-block \
	    --indent-col1-comments --pad-oper --pad-header --align-pointer=type --align-reference=type \
	    --add-brackets --convert-tabs --keep-one-line-statements --keep-one-line-blocks --lineend=linux \
	    --preserve-date --suffix=none --formatted $(PRETTYSRC)

.PHONY: all test clean pretty
