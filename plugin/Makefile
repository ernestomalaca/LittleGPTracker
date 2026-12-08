# trk2als: el motor del sinte en Linux (para probarlo en la nube), compilado
# como en el plugin: sin SDL (compat/) y con la misma lista de fuentes
#   make            -> build/render
SRC := $(shell cat engine/fuentes.txt) engine/ChanchoSynth.cpp engine/Shim.cpp compat/SDL2/SDL_compat.cpp
OBJ := $(patsubst %,build/%.o,$(subst ../,,$(SRC)))
DEF := -D_64BIT -DCPP_MEMORY -DSDL2
INC := -Icompat -I../sources
CXXFLAGS := -O2 -g -std=gnu++17 $(DEF) $(INC) -w
CFLAGS := -O2 -g $(DEF) $(INC) -w

# (como en projects/Makefile: lo de Mutable, el Open303 y el warp, con sus banderas)
MUT := ../sources/Externals/mutable
build/sources/Externals/mutable/%.o build/sources/Application/Instruments/PlaitsVoice.cpp.o build/sources/Application/Mixer/SendFx.cpp.o: \
	CXXFLAGS += -std=gnu++11 -DTEST -include cstdio -include cmath -I$(MUT)
build/sources/Application/Instruments/AcidVoice.cpp.o build/sources/Externals/open303/%.o: \
	CXXFLAGS += -I../sources/Externals/open303/DSPCode
SIG := ../sources/Externals/signalsmith
build/sources/Application/Instruments/WarpStretch.cpp.o: CXXFLAGS += -std=gnu++11 -O3 -ffast-math \
	-I$(SIG)/signalsmith-stretch/include -I$(SIG)/signalsmith-linear/include

build/render: build/tools/render.cpp.o $(OBJ)
	$(CXX) -o $@ $^ -lpthread

build/%.cpp.o: ../%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@
build/%.CPP.o: ../%.CPP
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@
build/%.c.o: ../%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@
build/%.cpp.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@
build/tools/%.cpp.o: tools/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

clean:
	rm -rf build
