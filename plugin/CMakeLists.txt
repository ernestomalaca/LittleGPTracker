# trk2als: Chancho Sinte, el sinte de Chancho 6 como plugin (AU / VST3)
# para Ableton Live. Es el mismo código de la consola (ver engine/).
#   cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build --config Release

cmake_minimum_required(VERSION 3.22)
project(ChanchoSinte VERSION 0.8.0)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_OSX_DEPLOYMENT_TARGET "10.15" CACHE STRING "")

include(FetchContent)
FetchContent_Declare(juce
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.4
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(juce)

set(FORMATS VST3)
if(APPLE)
    list(APPEND FORMATS AU)
else()
    list(APPEND FORMATS Standalone)   # (en Linux: para probar la ventana en la nube)
endif()

juce_add_plugin(ChanchoSinte
    COMPANY_NAME "Malaca Music Lab"
    BUNDLE_ID com.malacamusiclab.chanchosinte
    PLUGIN_MANUFACTURER_CODE Mala
    PLUGIN_CODE ChS1
    PRODUCT_NAME "Chancho Sinte"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    COPY_PLUGIN_AFTER_BUILD FALSE
    AU_MAIN_TYPE kAudioUnitType_MusicDevice
    VST3_CATEGORIES Instrument Synth
    FORMATS ${FORMATS})

juce_add_binary_data(ChanchoSinteDatos SOURCES recursos.zip fuente/DejaVuSansMono-Bold.ttf)

# --- Chancho entero (ver world/): las mismas fuentes que la consola, con el
# SDL de mentiras (compat/), y el motor del sinte (engine/)
file(STRINGS world/fuentes.txt CHANCHO_FUENTES)
set(MOTOR
    ${CHANCHO_FUENTES}
    engine/ChanchoSynth.cpp
    world/ChanchoWorld.cpp
    compat/SDL2/SDL_compat.cpp)

target_sources(ChanchoSinte PRIVATE src/Procesador.cpp src/Ventana.cpp ${MOTOR})

target_include_directories(ChanchoSinte PRIVATE
    compat
    ../sources)

target_compile_definitions(ChanchoSinte PRIVATE
    _64BIT CPP_MEMORY SDL2 _FEAT_MIDI_LOCK CHANCHO_PLUGIN
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)

# (como en projects/Makefile: Mutable, Open303 y el warp con sus banderas.
# La libc++ de la Mac usa fopen/fseek dentro de <fstream>: tinyxml los
# redefine como macros, así que <fstream> va antes que todo)
set(MUT ${CMAKE_CURRENT_SOURCE_DIR}/../sources/Externals/mutable)
set(SIG ${CMAKE_CURRENT_SOURCE_DIR}/../sources/Externals/signalsmith)
set(O303 ${CMAKE_CURRENT_SOURCE_DIR}/../sources/Externals/open303/DSPCode)
set(PRIMERO "-include;fstream;-include;sstream")
foreach(f ${CHANCHO_FUENTES})
    if(f MATCHES "Externals/mutable/")
        set_source_files_properties(${f} PROPERTIES COMPILE_OPTIONS "-DTEST;-include;cstdio;-include;cmath;-I${MUT};-w")
    elseif(f MATCHES "open303")
        set_source_files_properties(${f} PROPERTIES COMPILE_OPTIONS "${PRIMERO};-I${O303};-w")
    elseif(f MATCHES "\\.c$")
        set_source_files_properties(${f} PROPERTIES COMPILE_OPTIONS "-w")
    else()
        set_source_files_properties(${f} PROPERTIES COMPILE_OPTIONS "${PRIMERO};-w")
    endif()
endforeach()
set_source_files_properties(../sources/Application/Instruments/PlaitsVoice.cpp ../sources/Application/Mixer/SendFx.cpp ../sources/Application/Mixer/InsertFx.cpp
    PROPERTIES COMPILE_OPTIONS "-DTEST;-include;cstdio;-include;cmath;-I${MUT};-w")
set_source_files_properties(../sources/Application/Instruments/AcidVoice.cpp
    PROPERTIES COMPILE_OPTIONS "${PRIMERO};-I${O303};-w")
set_source_files_properties(../sources/Application/Instruments/WarpStretch.cpp
    PROPERTIES COMPILE_OPTIONS "${PRIMERO};-O3;-ffast-math;-I${SIG}/signalsmith-stretch/include;-I${SIG}/signalsmith-linear/include;-w")

target_link_libraries(ChanchoSinte
    PRIVATE
        ChanchoSinteDatos
        juce::juce_audio_utils
        juce::juce_audio_processors
        juce::juce_gui_basics
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags)
if(UNIX AND NOT APPLE)
    find_package(ALSA)
    if(ALSA_FOUND)
        target_link_libraries(ChanchoSinte PRIVATE ${ALSA_LIBRARIES})   # (en Linux, AudioIO de Chancho usa ALSA)
    endif()
endif()
