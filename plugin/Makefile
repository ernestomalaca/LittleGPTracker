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

# --- Chancho entero (para la ventana del plugin), con el SDL de mentiras:
#   make build/worldtest
WSRC := $(shell cat world/fuentes.txt)
WOBJ := $(patsubst %,wbuild/%.o,$(subst ../,,$(WSRC)))
WDEF := -D_64BIT -DCPP_MEMORY -DSDL2 -D_FEAT_MIDI_LOCK -DCHANCHO_PLUGIN
wbuild/%.cpp.o: CXXFLAGS = -O2 -g -std=gnu++03 $(WDEF) $(INC) -w
wbuild/%.CPP.o: CXXFLAGS = -O2 -g -std=gnu++03 $(WDEF) $(INC) -w
wbuild/%.cc.o: CXXFLAGS = -O2 -g -std=gnu++11 $(WDEF) $(INC) -w
wbuild/sources/Externals/mutable/%.o wbuild/sources/Application/Instruments/PlaitsVoice.cpp.o wbuild/sources/Application/Mixer/SendFx.cpp.o: \
	CXXFLAGS = -O2 -g -std=gnu++11 $(WDEF) $(INC) -w -DTEST -include cstdio -include cmath -I$(MUT)
wbuild/sources/Application/Instruments/AcidVoice.cpp.o wbuild/sources/Externals/open303/%.o: \
	CXXFLAGS = -O2 -g -std=gnu++03 $(WDEF) $(INC) -w -I../sources/Externals/open303/DSPCode
wbuild/sources/Application/Instruments/WarpStretch.cpp.o: CXXFLAGS = -O3 -g -std=gnu++11 -ffast-math $(WDEF) $(INC) -w \
	-I$(SIG)/signalsmith-stretch/include -I$(SIG)/signalsmith-linear/include
wbuild/%.cpp.o: ../%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@
wbuild/%.CPP.o: ../%.CPP
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@
wbuild/%.cc.o: ../%.cc
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@
wbuild/%.c.o: ../%.c
	@mkdir -p $(dir $@)
	$(CC) -O2 -g $(WDEF) $(INC) -w -c $< -o $@
wbuild/plugin/%.cpp.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) -O2 -g -std=gnu++17 $(WDEF) $(INC) -w -c $< -o $@

build/worldtest: wbuild/plugin/tools/worldtest.cpp.o wbuild/plugin/world/ChanchoWorld.cpp.o wbuild/plugin/compat/SDL2/SDL_compat.cpp.o $(WOBJ)
	@mkdir -p build
	$(CXX) -o $@ $^ -lpthread -lasound
