# Build di test su PC Linux (stessa logica e stessa interfaccia, senza PSL1GHT).
# Uso: make -f tools/host.mk && SSPI_SCRIPT=tools/test_script.txt ./host/sspi-host
CC      ?= gcc
CXX     ?= g++
CFLAGS  ?= -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-missing-field-initializers -std=gnu99 \
           -DSSPI_VERSION=\"1.0.0\" -DSSPI_BUILD=\"host\" -fsanitize=address,undefined
CXXFLAGS ?= -O1 -g -Wall -Wextra -std=gnu++98
LDFLAGS ?= -fsanitize=address,undefined
SRC     := $(filter-out source/platform_ps3.c,$(wildcard source/*.c))
CXXSRC  := $(wildcard source/*.cpp)
OBJ     := $(patsubst source/%.c,host/obj/%.o,$(SRC))
CXXOBJ  := $(patsubst source/%.cpp,host/obj/%.opp,$(CXXSRC))

host/sspi-host: $(OBJ) $(CXXOBJ)
	$(CC) $(LDFLAGS) -o $@ $^ -lcurl -lpthread -lm -lstdc++

host/obj/%.o: source/%.c source/*.h
	@mkdir -p host/obj
	$(CC) $(CFLAGS) -Isource -c $< -o $@

host/obj/%.opp: source/%.cpp source/*.h
	@mkdir -p host/obj
	$(CXX) $(CXXFLAGS) -Isource -c $< -o $@

clean:
	rm -rf host
