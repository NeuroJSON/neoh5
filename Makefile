# NeoH5 - build the library, tools and tests
#   make            static + shared library and tools
#   make test       run the test-suite (needs python3 + h5py + numpy)
#   make bench      speed, next to libhdf5
#   make wasm       WebAssembly and its JavaScript interface, in bindings/wasm/dist (needs Emscripten)
#   make test-wasm  tests of it (needs Node.js, and python3 + h5py + numpy)
#   make test-limits  random tests of builds with small limits, with and without mapped files
CXX      ?= g++
CC       ?= gcc
AR       ?= ar
OPT      ?= -O2
# the bundled jdai code gets a namespace of its own, so that a program may contain jdai as well
CXXFLAGS += -std=c++11 $(OPT) -fPIC -fvisibility=hidden -Wall -Wextra -Iinclude -Isrc -Isrc/jdai/include -DNEOH5_BUILD \
            -Djdai=neoh5_jdai
LIBS      = -lpthread
PYTHON   ?= python3

# the shared library's name and, on Windows, a library that needs no compiler run time
UNAME    := $(shell uname -s)
SHLIB     = lib/libneoh5.so
ifeq ($(UNAME),Darwin)
  SHLIB   = lib/libneoh5.dylib
endif
ifneq (,$(findstring NT,$(UNAME)))
  SHLIB   = lib/neoh5.dll
  LDFLAGS += -static
endif

SRC  = src/file.cpp src/dtype.cpp src/space.cpp src/group.cpp src/filters.cpp src/dataset.cpp src/virtual.cpp src/jdata.cpp src/jdwrite.cpp src/capi.cpp src/h5api.cpp
JDAI = src/jdai/deflate.cpp src/jdai/threads.cpp src/jdai/zstd.cpp

OBJ = $(SRC:src/%.cpp=build/%.o) $(JDAI:src/%.cpp=build/%.o)
TOOLS = bin/nh5ls

all: lib/libneoh5.a $(SHLIB) $(TOOLS)

build/%.o: src/%.cpp src/nh5.hpp src/handles.hpp src/jdata.hpp src/jdoc.hpp include/neoh5.h include/neoh5_hdf5.h $(wildcard src/jdai/*.hpp src/jdai/include/jdai/*.hpp)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

lib/libneoh5.a: $(OBJ)
	@mkdir -p lib
	$(AR) rcs $@ $^
$(SHLIB): $(OBJ)
	@mkdir -p lib
	$(CXX) -shared $(LDFLAGS) -o $@ $^ $(LIBS)

bin/%: tools/%.c lib/libneoh5.a
	@mkdir -p bin
	$(CXX) $(OPT) -Iinclude -x c++ $< -x none -o $@ lib/libneoh5.a $(LDFLAGS) $(LIBS)

test: all
	CC="$(CC)" CXX="$(CXX)" NEOH5_LINK="$(LDFLAGS) $(LIBS)" $(PYTHON) tests/run_tests.py

# builds in which small arrays are stored as large ones are
LIMITS = build/limits/libneoh5.so build/limits-nomaps/libneoh5.so
SEEDS ?= 100
build/limits/%.o: src/%.cpp $(wildcard src/*.hpp include/*.h src/jdai/*.hpp src/jdai/include/jdai/*.hpp)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -DNEOH5_SMALL_LIMITS -c $< -o $@
build/limits-nomaps/%.o: src/%.cpp $(wildcard src/*.hpp include/*.h src/jdai/*.hpp src/jdai/include/jdai/*.hpp)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -DNEOH5_SMALL_LIMITS -DNEOH5_NO_MAPS=1 -c $< -o $@
build/limits/libneoh5.so: $(SRC:src/%.cpp=build/limits/%.o) $(JDAI:src/%.cpp=build/limits/%.o)
	$(CXX) -shared $(LDFLAGS) -o $@ $^ $(LIBS)
build/limits-nomaps/libneoh5.so: $(SRC:src/%.cpp=build/limits-nomaps/%.o) $(JDAI:src/%.cpp=build/limits-nomaps/%.o)
	$(CXX) -shared $(LDFLAGS) -o $@ $^ $(LIBS)
test-limits: $(LIMITS:%=%.test)
build/%.so.test: build/%.so
	NEOH5_LIB=$< $(PYTHON) tests/test_jdwrite.py $(dir $<)work $(SEEDS)
	NEOH5_LIB=$< $(PYTHON) tests/test_cache.py $(dir $<)work $(SEEDS)

wasm:
	sh bindings/wasm/build.sh
test-wasm:
	$(PYTHON) bindings/wasm/test/test.py

# milliseconds to write and read, and the size of each file, with libhdf5 and with this library (.h5 and .pmat)
HDF5_CFLAGS ?= $(shell pkg-config --cflags hdf5-serial 2>/dev/null || pkg-config --cflags hdf5 2>/dev/null)
HDF5_LIBS   ?= $(shell pkg-config --libs hdf5-serial 2>/dev/null || pkg-config --libs hdf5 2>/dev/null)
REPEATS     ?= 5
bench: lib/libneoh5.a
	@mkdir -p build/bench
	$(CC) -O2 -DUSE_HDF5 $(HDF5_CFLAGS) bench/bench_hdf5.c -o build/bench/hdf5 $(HDF5_LIBS) -lm
	$(CC) -O2 -Iinclude -c bench/bench_hdf5.c -o build/bench/bench.o
	$(CXX) build/bench/bench.o -o build/bench/neoh5 lib/libneoh5.a $(LDFLAGS) $(LIBS)
	build/bench/hdf5 build/bench h5 $(REPEATS)
	build/bench/neoh5 build/bench h5 $(REPEATS)
	build/bench/neoh5 build/bench pmat $(REPEATS)

clean:
	rm -rf build lib bin bindings/wasm/dist

# source formatting; src/jdai is left as tools/import_jdai.py wrote it
ASTYLE    ?= astyle
# capi.cpp and h5api.cpp keep their extern "C" bodies at column 0, which astyle 3.1 would
# indent; they are formatted by hand in the same style
PRETTYSRC := $(filter-out src/capi.cpp src/h5api.cpp,$(wildcard src/*.cpp src/*.hpp include/*.h tools/*.c))

pretty:
	$(ASTYLE) --style=attach --indent=spaces=4 --indent-modifiers --indent-switches --indent-preproc-block \
	    --indent-col1-comments --pad-oper --pad-header --align-pointer=type --align-reference=type \
	    --add-brackets --convert-tabs --keep-one-line-statements --keep-one-line-blocks --lineend=linux \
	    --preserve-date --suffix=none --formatted $(PRETTYSRC)

.PHONY: all test test-limits wasm test-wasm bench clean pretty
