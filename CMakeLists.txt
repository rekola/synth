cmake_minimum_required(VERSION 3.10)

# set the project name
project(synth VERSION 0.1)

# Compile through ccache where it is installed; -DCMAKE_CXX_COMPILER_LAUNCHER= turns it off.
find_program(CCACHE_PROGRAM ccache)
if(CCACHE_PROGRAM)
  foreach(lang C CXX)
    if(NOT DEFINED CMAKE_${lang}_COMPILER_LAUNCHER)
      set(CMAKE_${lang}_COMPILER_LAUNCHER ${CCACHE_PROGRAM})
    endif()
  endforeach()
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED True)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(GNUInstallDirs)

# The full `synth` (--ui headless, the Launchpad, live MIDI and audio) builds
# everywhere; OFF gives the engine, the tests and a render-only `synth`
# (src/main_render.cpp). The terminal backend of cellui is POSIX only;
# on Windows the same UI (InteractiveUI) runs in cellui's Win32 window.
option(SYNTH_BUILD_INTERACTIVE "Build the full synth (headless mode, Launchpad, live audio/MIDI)" ON)
option(SYNTH_BUILD_TERMINAL_UI "Build the interactive UI (InteractiveUI: in the terminal, or on Windows in the window)" ON)

# Default to an optimized build when the generator supports build types (a
# plain `cmake -B build` with no CMAKE_BUILD_TYPE otherwise applies no -O
# flag at all - effectively -O0 - which is a real trap for an audio engine:
# it's not just slower, some paths (e.g. AmbisonicBinauralMixer's per-
# sample HRIR convolution) go from comfortably realtime to unusable
# without it). Multi-config generators (Ninja Multi-Config, Visual Studio)
# ignore CMAKE_BUILD_TYPE and already default their own per-config
# optimization, so this is skipped for those.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Choose the type of build." FORCE)
  set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS "Debug" "Release" "MinSizeRel" "RelWithDebInfo")
endif()

# "native" (default) squeezes every instruction the *building* machine's own
# CPU supports out of a local dev build - exactly wrong for anything whose
# output needs to reproduce across machines (a CI runner fleet that doesn't
# guarantee the same physical CPU build to build, tests/RenderTests.cpp's
# own golden-render hash test in particular). Override with e.g.
# -DSYNTH_MARCH=x86-64-v2 for a fixed, portable baseline instead - CI does
# this; local dev builds keep the performance-maximizing default.
set(SYNTH_MARCH "native" CACHE STRING "Value passed to -march (e.g. native, x86-64-v2, armv8-a) - a fixed value gives reproducible output across machines at the cost of not using that specific machine's full instruction set; 'native' (default) is the reverse trade-off, right for local dev builds.")
option(SYNTH_FAST_MATH "Compile with -ffast-math (reassociation, finite-math-only, flush-to-zero at startup). Off keeps only -fno-math-errno." ON)
if(SYNTH_FAST_MATH)
  set(SYNTH_FP_FLAGS "-ffast-math -fno-math-errno")
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    # Clang optimizes on -ffinite-math-only much harder than GCC does, and
    # code here uses infinity (e.g. BusEffect::idleAfterSeconds()).
    string(APPEND SYNTH_FP_FLAGS " -fno-finite-math-only")
  endif()
else()
  set(SYNTH_FP_FLAGS "-fno-math-errno")
endif()
# -Wno-psabi: without AVX the 32-byte vector types in dsp/Vec8.h are split by the
# compiler, and GCC warns that passing one by value to a function that isn't
# inlined would differ between units built with different -march. Everything
# using them is inline and the whole project is built with one -march.
# What canvas is built with: no warning flags of ours, and none of its own.
set(SYNTH_CANVAS_BASE_FLAGS "${CMAKE_CXX_FLAGS} -march=${SYNTH_MARCH} -w")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -march=${SYNTH_MARCH} -Wall -Wno-psabi -Wsuggest-override -Werror=return-local-addr -Werror=multichar -Werror=enum-compare -Werror=return-type -Werror=conversion-null -Werror=parentheses -Werror=switch -Werror=address -Werror=trigraphs -Werror=pointer-arith -Werror=cast-qual -Werror=non-virtual-dtor ${SYNTH_FP_FLAGS} -Werror=write-strings -Werror=return-local-addr -Wuninitialized -Wno-suggest-override -Werror=sign-conversion -Werror=sign-compare -Werror=sign-promo -Werror=duplicated-cond -Werror=duplicated-branches -Werror=logical-op -Werror=redundant-decls -Werror=cast-align -Wformat=2 -Werror=format -Werror=shadow -Werror=missing-declarations")
# -Wnull-dereference deliberately not enabled: at -O2 with heavy inlining it
# produces false positives inside ordinary std::vector/std::unordered_map
# iteration (GCC misattributes an optimizer-derived diagnostic through the
# inlined STL code, not an issue with our code or a vendored header) -
# confirmed against this codebase/GCC 13 combination, not a hypothetical.

# -Wconversion (broader than -Wsign-conversion - also catches float<->int
# narrowing) is a real candidate for a future pass now that
# -Wsign-conversion itself is clean, but hasn't been measured against this
# codebase yet.

option(SYNTH_ENABLE_PROFILING "Build with -pg (gprof) instrumentation" OFF)
if(SYNTH_ENABLE_PROFILING)
  add_compile_options(-pg)
  add_link_options(-pg)
endif()

option(SYNTH_ENABLE_SANITIZERS "Build with -fsanitize=address,undefined" OFF)
if(SYNTH_ENABLE_SANITIZERS)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

# ThreadSanitizer. Cannot be combined with ASan, so it is a configuration of
# its own (build/tsan). The system's Cairo, Pango and ALSA are not
# instrumented: TSan sees their locks, not their internals.
option(SYNTH_ENABLE_TSAN "Build with -fsanitize=thread" OFF)
if(SYNTH_ENABLE_TSAN)
  if(SYNTH_ENABLE_SANITIZERS)
    message(FATAL_ERROR "SYNTH_ENABLE_TSAN cannot be combined with SYNTH_ENABLE_SANITIZERS (ASan and TSan exclude each other)")
  endif()
  add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
  add_link_options(-fsanitize=thread)
endif()

# Engine library: song model, playback, instruments and effects. Has no
# dependency on the terminal UI or audio device (ALSA), so it can
# be linked into the test suite and any future offline tooling.
add_library(synth_engine STATIC
	src/doc/Document.cpp
	src/doc/UndoHistory.cpp
	src/instruments/Oscillator.cpp
	src/instruments/PadSynth.cpp
	src/instruments/Noise.cpp
	src/instruments/FM.cpp
	src/instruments/Additive.cpp
	src/instruments/AdditiveModel.cpp
	src/instruments/SinusoidBank.cpp
	src/instruments/OscillatorShapingChain.cpp
	src/instruments/PadSynthPartialProfile.cpp
	src/instruments/PadSynthTable.cpp
	src/instruments/InstrumentLibrary.cpp
	src/Controller.cpp
	src/instruments/SoundFont.cpp
	src/instruments/SF2Modulator.cpp
	src/model/Song.cpp
	src/model/DefaultSong.cpp
	src/model/PlaybackContent.cpp
	src/model/PatternView.cpp
	src/model/SampleStore.cpp
	src/model/ClipView.cpp
	src/model/ArrangementView.cpp
	src/model/Clip.cpp
	src/model/SongObject.cpp
	src/model/LeafTrack.cpp
	src/model/InstrumentTrack.cpp
	src/model/PercussionTrack.cpp
	src/model/InstrumentPool.cpp
	src/model/Routing.cpp
	src/model/RoutingTargets.cpp
	src/model/SongSource.cpp
	src/model/TrackNodes.cpp
	src/model/TrackCompiler.cpp
	src/model/SongStructure.cpp
	src/model/RhythmPatternLibrary.cpp
	third_party/tinyxml2/tinyxml2.cpp
	src/effects/ResonantFilter.cpp
	src/effects/BiquadFilter.cpp
	src/effects/Equalizer.cpp
	src/effects/Distortion.cpp
	src/effects/Tremolo.cpp
	src/effects/Chorus.cpp
	src/effects/Phaser.cpp
	src/dsp/ChorusEngine.cpp
	src/dsp/GranularEngine.cpp
	src/bus/BusEffect.cpp
	src/bus/BusEffectRegistry.cpp
	src/bus/FDNReverb.cpp
	src/bus/MultiTapDelay.cpp
	src/bus/GranularCloud.cpp
	src/bus/SendBusProcessor.cpp
	src/bus/Haze.cpp
	src/ambisonic/AmbisonicDiffuseEncoder.cpp
	src/ambisonic/AmbisonicStackEncoder.cpp
	src/effects/Amplifier.cpp
	src/effects/EnvelopeFilter.cpp
	src/effects/Compressor.cpp
	src/effects/EffectEdits.cpp
	src/effects/EffectParameters.cpp
	src/effects/TapeDegradation.cpp
	src/effects/EffectRegistry.cpp
	src/dsp/TapeTransport.cpp
	src/playback/Player.cpp
	src/playback/CallbackStats.cpp
	src/playback/ClipPlayer.cpp
	src/playback/TrackFifo.cpp
	src/playback/RenderWorkers.cpp
	src/playback/MidiNoteInput.cpp
	src/playback/ChordPlayer.cpp
	src/playback/LiveNotes.cpp
	src/playback/VisualizationThread.cpp
	src/dsp/DiracAnalyzer.cpp
	src/instruments/OscillatorKernel.cpp
	src/audio/DeviceSettings.cpp
	src/audio/OfflineRenderer.cpp
	src/audio/NullAudio.cpp
	src/audio/OutputRing.cpp
	src/audio/InputRing.cpp
	src/audio/CaptureSink.cpp
	src/dsp/StreamResampler.cpp
	src/midi/MidiInbox.cpp
	src/audio/SampleFileLoader.cpp
	src/audio/TimeStretcher.cpp
	src/model/PatternBlockOps.cpp
	src/model/JustIntonation.cpp
	src/model/DegreeGraph.cpp
	src/model/SongDegrees.cpp
	src/model/Chords.cpp
	src/model/ChordStack.cpp
	src/model/PatternGrid.cpp
	src/model/ArrangementOps.cpp
	src/model/SeekIndex.cpp
	src/ui/PatternScroll.cpp
	src/ui/ArrangementPatternSource.cpp
	src/ui/ScenePatternSource.cpp
	src/launchpad/LaunchpadLayout.cpp
	src/launchpad/LaunchpadProtocol.cpp
	src/model/SampleTrack.cpp
	src/model/SampleContent.cpp
	src/model/WaveformPeaks.cpp
	src/ambisonic/MixerFactory.cpp
	src/util/ShutdownSignal.cpp
	src/util/FileOpen.cpp
	src/cli/CommonOptions.cpp
	src/util/Notifier.cpp
	src/util/Paths.cpp
	src/util/ThreadSupport.cpp
	src/util/RtAudit.cpp
	src/util/RtHeap.cpp
	src/util/Retire.cpp
	src/model/SampleVariants.cpp
	src/util/WaitSet.cpp
	src/launchpad/LaunchpadIO.cpp
)
target_include_directories(synth_engine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
# Vendored code (third_party/) as a SYSTEM include path: headers reached
# through it (tinyxml2.h, pocketfft_hdronly.h) are exempted from our own
# warning flags, since we don't reformat/refactor vendored files to chase
# them. tinyxml2.cpp is compiled directly as its own translation unit
# rather than merely #include'd, so the SYSTEM include path doesn't cover
# it - its warnings are separately silenced below.
target_include_directories(synth_engine SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
set_source_files_properties(third_party/tinyxml2/tinyxml2.cpp PROPERTIES COMPILE_OPTIONS "-w")
target_link_libraries(synth_engine PUBLIC m sndfile fmt pthread)
if(WIN32)
  target_link_libraries(synth_engine PUBLIC avrt ole32 uuid winmm)
  # The Windows audio and MIDI backends; the engine library holds them like
  # the portable ones, and the interactive program picks them up from there.
  target_sources(synth_engine PRIVATE
    src/audio/AudioDevicesWasapi.cpp
    src/audio/WasapiAudio.cpp
    src/audio/WasapiEndpoints.cpp
    src/midi/WinMmDevices.cpp
    src/midi/WinMmMidiInput.cpp
    src/midi/WinMmMidiPorts.cpp)
endif()

target_include_directories(synth_engine PRIVATE ${CMAKE_CURRENT_BINARY_DIR})

# Cell UI (github.com/rekola/cellui): the UI library, which also owns the
# utf8proc dependency (grapheme-aware text width). Fetched at a pinned
# commit (bump it when cellui changes); to work on both at once, configure
# with -DFETCHCONTENT_SOURCE_DIR_CELLUI=/path/to/cellui. Built with these
# same flags.
enable_testing()  # before the subdirectory, so its tests register here too
# It also brings canvas (2D drawing for the scopes' pixel versions), built
# without our warning flags.
set(CELLUI_CANVAS_CXX_FLAGS "${SYNTH_CANVAS_BASE_FLAGS}")
# The window backend (cellui/gtk/, --ui window) is optional: GTK 4.10 or later,
# Linux only, found with pkg-config, and without it the terminal is the only
# UI (cmake says so).
set(SYNTH_ENABLE_GTK_DEFAULT OFF)
if(NOT WIN32 AND NOT APPLE)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(SYNTH_GTK4 QUIET gtk4>=4.10)
  endif()
  if(SYNTH_GTK4_FOUND)
    set(SYNTH_ENABLE_GTK_DEFAULT ON)
  endif()
endif()
# The ALSA audio and MIDI backends: Linux. macOS has none yet, so the
# interactive program there runs on --null-audio, with no MIDI (also
# selectable on Linux, to build that configuration).
set(SYNTH_ENABLE_ALSA_DEFAULT ON)
if(WIN32 OR APPLE)
  set(SYNTH_ENABLE_ALSA_DEFAULT OFF)
endif()
option(SYNTH_ENABLE_ALSA "Build the ALSA audio and MIDI backends" ${SYNTH_ENABLE_ALSA_DEFAULT})
if(SYNTH_ENABLE_ALSA AND (WIN32 OR APPLE))
  message(FATAL_ERROR "SYNTH_ENABLE_ALSA: ALSA is Linux only")
endif()
set(SYNTH_ENABLE_COREAUDIO_DEFAULT OFF)
if(APPLE)
  set(SYNTH_ENABLE_COREAUDIO_DEFAULT ON)
endif()
option(SYNTH_ENABLE_COREAUDIO "Build the Core Audio output (macOS)" ${SYNTH_ENABLE_COREAUDIO_DEFAULT})
if(SYNTH_ENABLE_COREAUDIO AND NOT APPLE)
  message(FATAL_ERROR "SYNTH_ENABLE_COREAUDIO: Core Audio is macOS only")
endif()
option(SYNTH_ENABLE_COREMIDI "Build the Core MIDI input (macOS)" ${SYNTH_ENABLE_COREAUDIO_DEFAULT})
if(SYNTH_ENABLE_COREMIDI AND NOT APPLE)
  message(FATAL_ERROR "SYNTH_ENABLE_COREMIDI: Core MIDI is macOS only")
endif()
option(SYNTH_ENABLE_GTK "Build the GTK 4 window UI (--ui window)" ${SYNTH_ENABLE_GTK_DEFAULT})
if(SYNTH_ENABLE_GTK AND NOT SYNTH_GTK4_FOUND)
  message(FATAL_ERROR "SYNTH_ENABLE_GTK requested but GTK 4.10 or later was not found (install libgtk-4-dev)")
endif()
if(NOT SYNTH_ENABLE_GTK)
  message(STATUS "Window UI: not built (GTK 4.10 or later not enabled or not found; --ui window unavailable)")
endif()
set(CELLUI_ENABLE_GTK ${SYNTH_ENABLE_GTK})
# The Vulkan window (--ui vulkan) is optional, Linux only: the system's SDL3 (libsdl3-dev, Ubuntu 25.04 and
# later), never built from source, and a Vulkan device at run time. On where SDL3 is found, as GTK is.
set(SYNTH_ENABLE_VULKAN_DEFAULT OFF)
if(NOT WIN32 AND NOT APPLE)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(SYNTH_SDL3 QUIET sdl3)
  endif()
  if(SYNTH_SDL3_FOUND)
    set(SYNTH_ENABLE_VULKAN_DEFAULT ON)
  endif()
endif()
option(SYNTH_ENABLE_VULKAN "Build the Vulkan window UI (--ui vulkan, Linux)" ${SYNTH_ENABLE_VULKAN_DEFAULT})
if(SYNTH_ENABLE_VULKAN AND NOT SYNTH_SDL3_FOUND)
  message(FATAL_ERROR "SYNTH_ENABLE_VULKAN requested but SDL3 was not found (install libsdl3-dev)")
endif()
if(NOT SYNTH_ENABLE_VULKAN)
  message(STATUS "Vulkan window: not built (SDL3 not enabled or not found; --ui vulkan has no window)")
endif()
if(SYNTH_ENABLE_VULKAN)
  set(CELLUI_ENABLE_SDL ON CACHE STRING "" FORCE)
else()
  set(CELLUI_ENABLE_SDL OFF CACHE STRING "" FORCE)
endif()
include(FetchContent)
FetchContent_Declare(cellui
  GIT_REPOSITORY https://github.com/rekola/cellui
  GIT_TAG aada5c5b099464fa3e35186758fb7c50c9aed2f7)
FetchContent_MakeAvailable(cellui)
target_link_libraries(synth_engine PUBLIC cellui)

# SoundTouch (pitch-preserving time-stretch, src/audio/TimeStretcher.cpp -
# used by SampleTrackState::triggerClip() when a clip's own recorded tempo
# disagrees with the song's current one). Not optional the way libmysofa
# is below: a resample-based pitch-shifted fallback was explicitly
# rejected for this (changing a real recording's own pitch as a side
# effect of a tempo-only correction is a correctness defect, not a
# quality shortfall - see TimeStretcher.h's own comment), so there is no
# degraded mode to fall back to. Same find_library/find_path shape as
# the other libraries here, even though libsoundtouch-dev also
# ships a pkg-config file.
find_library(SOUNDTOUCH_LIBRARY SoundTouch)
find_path(SOUNDTOUCH_INCLUDE_DIR soundtouch/SoundTouch.h)
if(NOT (SOUNDTOUCH_LIBRARY AND SOUNDTOUCH_INCLUDE_DIR))
  message(FATAL_ERROR "libsoundtouch not found (install libsoundtouch-dev)")
endif()
target_include_directories(synth_engine PRIVATE ${SOUNDTOUCH_INCLUDE_DIR})
target_link_libraries(synth_engine PUBLIC ${SOUNDTOUCH_LIBRARY})

# Experimental, out-of-spec GM-family channel-pressure heuristic defaults
# (SoundFont.cpp - injects a vibrato/filter-cutoff modulator for presets
# that never authored their own channel-pressure connection). Off by
# default: doesn't feel good to play without a pressure-floor fix that
# hasn't landed yet, and isn't
# part of the SF2 spec - real, file-authored channel-pressure modulators
# (SF2Modulator.cpp) always work regardless of this setting. PUBLIC so
# the same macro is visible to tests/SF2ModulatorTests.cpp too (linked
# against synth_engine), which has its own heuristic-specific tests
# guarded the same way.
option(SYNTH_ENABLE_SF2_PRESSURE_HEURISTICS "Enable the experimental GM-family channel-pressure heuristic defaults" OFF)
if(SYNTH_ENABLE_SF2_PRESSURE_HEURISTICS)
  target_compile_definitions(synth_engine PUBLIC SYNTH_ENABLE_SF2_PRESSURE_HEURISTICS)
endif()

# Optional binaural ambisonic decoder: only libmysofa (HRIR loading) is an
# external dependency - the FOA encode/decode math itself
# (AmbisonicEncoding.h) has no dependency of its own. AmbisonicStereoMixer
# (the cardioid stereo decoder) always compiles, no matter this setting.
find_library(MYSOFA_LIBRARY mysofa)
find_path(MYSOFA_INCLUDE_DIR mysofa.h)
if(MYSOFA_LIBRARY AND MYSOFA_INCLUDE_DIR)
  set(SYNTH_ENABLE_BINAURAL_DEFAULT ON)
else()
  set(SYNTH_ENABLE_BINAURAL_DEFAULT OFF)
endif()
option(SYNTH_ENABLE_BINAURAL "Build the libmysofa-based binaural ambisonic decoder" ${SYNTH_ENABLE_BINAURAL_DEFAULT})

if(SYNTH_ENABLE_BINAURAL)
  if(NOT (MYSOFA_LIBRARY AND MYSOFA_INCLUDE_DIR))
    message(FATAL_ERROR "SYNTH_ENABLE_BINAURAL requested but libmysofa was not found (install libmysofa-dev)")
  endif()
  target_sources(synth_engine PRIVATE src/ambisonic/AmbisonicBinauralMixer.cpp src/ambisonic/AmbisonicMagLSDecoder.cpp src/ambisonic/SofaHrtf.cpp)
  target_compile_definitions(synth_engine PUBLIC SYNTH_HAVE_LIBMYSOFA)
  target_include_directories(synth_engine PRIVATE ${MYSOFA_INCLUDE_DIR})
  target_link_libraries(synth_engine PUBLIC ${MYSOFA_LIBRARY})
endif()

# Embeds THIRD_PARTY_LICENSES.md into a generated header at build time (not
# read from disk at runtime, so `--licenses` works regardless of the
# binary's working directory/install location - see main.cpp) - the .md
# file stays the single source of truth; this just duplicates its content
# into a form main.cpp can print.
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/THIRD_PARTY_LICENSES.md SYNTH_THIRD_PARTY_LICENSES_CONTENT)
configure_file(
	${CMAKE_CURRENT_SOURCE_DIR}/ThirdPartyLicenses.h.in
	${CMAKE_CURRENT_BINARY_DIR}/generated/ThirdPartyLicenses.h
	@ONLY
)

if(SYNTH_BUILD_INTERACTIVE)
  # The UI layer (the app-level UI, the Launchpad logic, the headless
  # backend and, if built, the terminal UI) is a library of its own so the
  # tests can drive the terminal UI on Cell UI's test terminal.
  add_library(synth_ui STATIC
  	src/ui/CommandDescriptions.cpp
  	src/ui/UI.cpp
  	src/ui/RoutingText.cpp
  	src/ui/RouteRow.cpp
  	src/ui/SongSettings.cpp
  	src/launchpad/LaunchpadManager.cpp
  	src/ui/HeadlessUI.cpp
  )
  target_link_libraries(synth_ui PUBLIC synth_engine)
  if(SYNTH_BUILD_TERMINAL_UI)
    if(WIN32)
      target_sources(synth_ui PRIVATE src/util/StderrCapture.cpp)
    endif()
    target_sources(synth_ui PRIVATE
      src/ui/DegreeGraphDialog.cpp
      src/ui/DegreeGraphPanel.cpp
      src/ui/DegreeGraphView.cpp
      src/ui/BundledFonts.cpp
      src/ui/ClipProperties.cpp
      src/ui/EffectsRack.cpp
      src/ui/RackLayout.cpp
      src/ui/RackPanel.cpp
      src/ui/RackPanels.cpp
      src/ui/InteractiveUI.cpp
      src/ui/MeterSlotSink.cpp
      src/ui/SpectrumSlotSink.cpp
      src/ui/WaveformSlotSink.cpp
      src/ui/HeatmapSlotSink.cpp
      src/ui/OutlineView.cpp
      src/ui/MessagesView.cpp
      src/ui/PatternEditor.cpp
      src/ui/ArrangementGrid.cpp
      src/ui/ClipGrid.cpp)
  endif()

  # add the executable
  add_executable(synth src/main.cpp)
  target_include_directories(synth PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
  target_link_libraries(synth synth_ui)
  # The global operator new/delete: the audio thread's real-time heap and
  # the callback allocation counters (util/RtHeap.h, util/RtAudit.h).
  target_sources(synth PRIVATE src/util/RtHeapNew.cpp)

  if(NOT WIN32)
    if(SYNTH_ENABLE_ALSA)
      target_compile_definitions(synth_engine PUBLIC SYNTH_HAVE_ALSA)
      # AudioDevices lists the choices UI's device pickers show.
      target_sources(synth_ui PRIVATE src/audio/AudioDevices.cpp)
      target_sources(synth PRIVATE
        src/audio/AlsaAudio.cpp
        src/midi/AlsaMidiPorts.cpp)
      target_sources(synth_ui PRIVATE src/midi/AlsaMidiInput.cpp)
      target_link_libraries(synth_ui PUBLIC asound)
      target_link_libraries(synth asound)
    else()
      # No sound output or MIDI: the program runs with --null-audio.
      target_sources(synth_ui PRIVATE src/audio/AudioDevicesNone.cpp src/midi/NoMidi.cpp)
      if(SYNTH_ENABLE_COREMIDI)
        # Input, and the two-way ports a Launchpad is on.
        target_compile_definitions(synth_engine PUBLIC SYNTH_HAVE_COREMIDI)
        target_sources(synth_ui PRIVATE src/midi/CoreMidiInput.cpp src/midi/CoreMidiPorts.cpp)
        target_link_libraries(synth_ui PUBLIC "-framework CoreMIDI" "-framework CoreFoundation")
      endif()
      if(SYNTH_ENABLE_COREAUDIO)
        # Output and input on any device.
        target_compile_definitions(synth_engine PUBLIC SYNTH_HAVE_COREAUDIO)
        target_sources(synth_ui PRIVATE src/audio/CoreAudioAudio.cpp src/audio/CoreAudioOutput.cpp src/audio/CoreAudioInput.cpp)
        target_link_libraries(synth_ui PUBLIC "-framework AudioToolbox" "-framework CoreAudio" "-framework CoreFoundation")
      endif()
    endif()
  endif()

  if(SYNTH_BUILD_TERMINAL_UI)
    target_compile_definitions(synth PRIVATE SYNTH_TERMINAL_UI)
    # The bundled font (src/ui/BundledFonts.cpp): beside the program in a build tree and in the Windows installer, as
    # share/synth/fonts, and in the same place under the prefix once installed.
    set(SYNTH_NOTO_MUSIC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/noto-music)
    add_custom_command(TARGET synth POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:synth>/share/synth/fonts
      COMMAND ${CMAKE_COMMAND} -E copy_if_different ${SYNTH_NOTO_MUSIC_DIR}/NotoMusic-Regular.ttf ${SYNTH_NOTO_MUSIC_DIR}/OFL.txt
              $<TARGET_FILE_DIR:synth>/share/synth/fonts
      VERBATIM)
    install(FILES ${SYNTH_NOTO_MUSIC_DIR}/NotoMusic-Regular.ttf ${SYNTH_NOTO_MUSIC_DIR}/OFL.txt
            DESTINATION ${CMAKE_INSTALL_DATADIR}/synth/fonts)
    file(RELATIVE_PATH SYNTH_FONTS_FROM_BINDIR ${CMAKE_INSTALL_FULL_BINDIR} ${CMAKE_INSTALL_FULL_DATADIR}/synth/fonts)
    target_compile_definitions(synth_ui PRIVATE SYNTH_FONTS_FROM_BINDIR="${SYNTH_FONTS_FROM_BINDIR}")
    if(SYNTH_ENABLE_GTK)
      target_compile_definitions(synth PRIVATE SYNTH_GTK_UI)
    endif()
  endif()

  if(NOT WIN32 AND SYNTH_ENABLE_ALSA)
  # Optional PipeWire: lets the device pickers and --list-devices list the
  # audio server's own inputs and outputs (AudioDevices.cpp). Selection itself
  # goes through ALSA's pipewire plugin, so nothing else changes; without
  # libpipewire the lists fall back to ALSA's own PCM names, which on a
  # PipeWire system show little more than "default".
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(PIPEWIRE IMPORTED_TARGET libpipewire-0.3)
  endif()
  if(PIPEWIRE_FOUND)
    set(SYNTH_ENABLE_PIPEWIRE_DEFAULT ON)
  else()
    set(SYNTH_ENABLE_PIPEWIRE_DEFAULT OFF)
  endif()
  option(SYNTH_ENABLE_PIPEWIRE "Build with libpipewire for listing PipeWire devices" ${SYNTH_ENABLE_PIPEWIRE_DEFAULT})
  if(NOT SYNTH_ENABLE_PIPEWIRE)
    message(STATUS "libpipewire not used: the device pickers will list sound cards only"
                   " (install libpipewire-0.3-dev and re-run cmake for the audio server's own list)")
  endif()
  if(SYNTH_ENABLE_PIPEWIRE)
    if(NOT PIPEWIRE_FOUND)
      message(FATAL_ERROR "SYNTH_ENABLE_PIPEWIRE requested but libpipewire was not found (install libpipewire-0.3-dev)")
    endif()
    target_compile_definitions(synth_ui PRIVATE SYNTH_HAVE_PIPEWIRE)
    target_link_libraries(synth_ui PUBLIC PkgConfig::PIPEWIRE)
  endif()
  endif()

else()
  add_executable(synth src/main_render.cpp)
  target_include_directories(synth PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
  target_link_libraries(synth synth_engine)
  target_sources(synth PRIVATE src/util/RtHeapNew.cpp)
endif()

# A block-by-block render benchmark with allocation sites (tools/rtbench).
option(SYNTH_BUILD_BENCH "Build synth_rtbench, the audio callback benchmark" OFF)
if(SYNTH_BUILD_BENCH AND NOT WIN32)
  add_executable(synth_rtbench tools/rtbench/rtbench.cpp src/util/RtHeapNew.cpp)
  target_link_libraries(synth_rtbench synth_engine)
  target_link_options(synth_rtbench PRIVATE -rdynamic)
endif()

install(TARGETS synth RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

enable_testing()
add_subdirectory(tests)
