add_executable(synth_tests
	test_main.cpp
	../src/util/RtHeapNew.cpp
	DocumentTests.cpp
	SongEditTests.cpp
	ContentPublishingTests.cpp
	SongDocumentTests.cpp
	UndoTests.cpp
	TrackDocumentTests.cpp
	PatternViewTests.cpp
	ClipArrangementViewTests.cpp
	MetronomeTests.cpp
	LevelMeterTests.cpp
	TrackClipLatchTests.cpp
	SpectrumCurveTests.cpp
	WaveformCurveTests.cpp
	AudioBufferTests.cpp
	AudioFlagTests.cpp
	RtHeapTests.cpp
	RealtimeTests.cpp
	TrackFifoTests.cpp
	ChannelBankTests.cpp
	ChannelConfigurationTests.cpp
	TunerTests.cpp
	RenderTests.cpp
	FMTests.cpp
	ControllerTests.cpp
	DeviceSettingsTests.cpp
	DeviceLabelsTests.cpp
	PatternBlockOpsTests.cpp
	JustIntonationTests.cpp
	DegreeGraphTests.cpp
	SongDegreesTests.cpp
	LiveNotesTests.cpp
	ChordsTests.cpp
	ChordLevelsTests.cpp
	HammerTests.cpp
	AnchoredChordsTests.cpp
	GamutTests.cpp
	DiamondScaleTests.cpp
	SeikilosTests.cpp
	ArrangementChangesTests.cpp
	MesomedesTests.cpp
	AthenaeusTests.cpp
	KeyboardNotesTests.cpp
	SpatialPlacementTests.cpp
	TuningCorrectionOpsTests.cpp
	PatternSourceTests.cpp
	ArrangementOpsTests.cpp
	ArrangementTests.cpp
	PatternScrollTests.cpp
	PatternBreakTests.cpp
	TempoCommandTests.cpp
	CommandTests.cpp
	ChoiceMatchTests.cpp
	AzimuthSlideTests.cpp
	OvertoneGlideTests.cpp
	PeakLimiterTests.cpp
	PitchSlideTests.cpp
	LegatoTests.cpp
	TuningCorrectionPitchTests.cpp
	GlobalPitchTests.cpp
	SamplePitchTests.cpp
	SendSetCommandTests.cpp
	SendLiveUpdateTests.cpp
	PerformanceTests.cpp
	SongTests.cpp
	ScaleTests.cpp
	ShutdownSignalTests.cpp
	MidiNoteInputTests.cpp
	ChordGrouperTests.cpp
	LaunchpadLayoutTests.cpp
	LaunchpadProtocolTests.cpp
	LaunchpadTimingTests.cpp
	ClipPlayerTests.cpp
	LivePlaybackTests.cpp
	SceneFollowTests.cpp
	TransportTimingTests.cpp
	PercussionTrackTests.cpp
	SF2ModulatorTests.cpp
	InstrumentResolverTests.cpp
	GeneratorOverrideTests.cpp
	OutOfRangeTests.cpp
	EnvelopeFilterTests.cpp
	VoiceLoudnessTests.cpp
	VelocityTests.cpp
	AmbisonicEncodingTests.cpp
	AmbisonicMagLSDecoderTests.cpp
	ChorusEngineTests.cpp
	AllpassFilterTests.cpp
	SpectralEnvelopeRemapTests.cpp
	OscillatorShapingChainTests.cpp
	PadSynthPartialProfileTests.cpp
	FloorReflectionTests.cpp
	NoiseGeneratorTests.cpp
	FDNReverbTests.cpp
	MultiTapDelayTests.cpp
	BusEffectRegistryTests.cpp
	GranularEngineTests.cpp
	GranularCloudTests.cpp
	VisualizationThreadTests.cpp
	DiracAnalyzerTests.cpp
	HalfbandFilterTests.cpp
	AmbisonicDiffuseEncoderTests.cpp
	SendBusProcessorTests.cpp
	StructuralSilenceTests.cpp
	BusEffectLiveUpdateTests.cpp
	TrackEffectLiveUpdateTests.cpp
	ModulationTests.cpp
	ResonantFilterReleaseTests.cpp
	HazeTests.cpp
	FractionalDelayLineTests.cpp
	TapeTransportTests.cpp
	TapeVoiceLifecycleTests.cpp
	HashFieldTests.cpp
	PlayerMultiBufferTests.cpp
	NullAudioTests.cpp
	PlatformAudioMidiTests.cpp
	CaptureTests.cpp
	PathsTests.cpp
	WindowsBackendTests.cpp
	WaitSetTests.cpp
	LaunchpadIOTests.cpp
	SongStructureTests.cpp
	SampleTrackTests.cpp
	TimeStretcherTests.cpp
	RecordingRingBufferTests.cpp
	MonoFifoTests.cpp
	LaunchpadPanTests.cpp
	RhythmPatternLibraryTests.cpp
	SwingTests.cpp
	TimeSignatureTests.cpp
	TempoTests.cpp
	ValueRampTests.cpp
	SinusoidBankTests.cpp
	AdditiveTests.cpp
	PadSynthTests.cpp
	InstrumentLibraryTests.cpp
	OscillatorArrayTests.cpp
	AmbisonicStackEncoderTests.cpp
)

target_link_libraries(synth_tests synth_engine)
# LaunchpadManager lives in synth_ui, which every interactive build has (the
# terminal UI tests below need a terminal; this one does not).
if(SYNTH_BUILD_INTERACTIVE)
  target_sources(synth_tests PRIVATE LaunchpadStepViewTests.cpp LaunchpadEditorEntryTests.cpp)
  target_compile_definitions(synth_tests PRIVATE SYNTH_TESTS_HAVE_UI)
  target_link_libraries(synth_tests synth_ui)
endif()
# The terminal UI, driven on Cell UI's test terminal (no tty or window, so it runs on every platform).
if(SYNTH_BUILD_INTERACTIVE AND SYNTH_BUILD_TERMINAL_UI)
  target_sources(synth_tests PRIVATE InteractiveUITests.cpp InteractiveUIViewTests.cpp ScopeGraphicsTests.cpp RackTests.cpp RackLayoutTests.cpp ChordEntryTests.cpp ThemeTests.cpp MenuCommandTests.cpp MenuBarSemanticsTests.cpp
    BundledFontTests.cpp)
  target_link_libraries(synth_tests cellui_testing)
endif()
target_compile_definitions(synth_tests PRIVATE
	TESTS_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
	TESTS_SONGS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../songs"
	TESTS_FONT_FILE="${CMAKE_CURRENT_SOURCE_DIR}/../third_party/noto-music/NotoMusic-Regular.ttf"
	TESTS_SCRATCH_DIR="${CMAKE_CURRENT_BINARY_DIR}"
	SYNTH_MARCH="${SYNTH_MARCH}")

add_test(NAME synth_tests COMMAND synth_tests)
if(SYNTH_ENABLE_TSAN)
  # The system libraries are not instrumented (cellui's tools/tsan.supp says which accesses that hides).
  set_tests_properties(synth_tests PROPERTIES ENVIRONMENT "TSAN_OPTIONS=suppressions=${cellui_SOURCE_DIR}/tools/tsan.supp")
endif()

# Guards against a reintroduced rand()/srand()/non-portable <random>
# distribution anywhere in the tree - see the script's own doc comment.
# Registered as its own CTest test (not folded into synth_tests above)
# since it's a plain source-tree scan with no need for the actual test
# binary at all - it runs even if the C++ build itself is broken.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
  add_test(NAME no_banned_randomness
	   COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/../tools/check_no_banned_randomness.py)
  add_test(NAME no_terminal_charts
           COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/../tools/check_no_terminal_charts.py)
  # No text-to-float conversion that consults the locale: use float_text::parse().
  add_test(NAME no_locale_numbers
	   COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/../tools/check_no_locale_numbers.py)
  # The real binary on pipes and a pty, as a person or a script uses it: commands in, plain text out (no test-only
  # protocol). Linux only: the scripts have been run nowhere else, and the Windows jobs run their own smoke tests.
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TARGET synth AND SYNTH_BUILD_INTERACTIVE)
    foreach(script verify_dumb verify_headless)
      add_test(NAME synth_pipe_${script}
               COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/../tools/e2e/${script}.py)
      set_tests_properties(synth_pipe_${script} PROPERTIES
        ENVIRONMENT "SYNTH_BINARY=$<TARGET_FILE:synth>" TIMEOUT 180)
    endforeach()
  endif()
endif()

# CoreAudioAudio against a stand-in for the system's output unit, where the real
# one is not built (the Windows port has no pollable Notifier).
if(NOT WIN32 AND NOT SYNTH_ENABLE_COREAUDIO)
  target_sources(synth_tests PRIVATE CoreAudioAudioTests.cpp ../src/audio/CoreAudioAudio.cpp)
endif()
