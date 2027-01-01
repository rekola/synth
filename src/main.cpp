#ifdef _WIN32
#include "ui/Theme.h"
#include "audio/WasapiAudio.h"
#elif defined(SYNTH_HAVE_ALSA)
#include "audio/AlsaAudio.h"
#elif defined(SYNTH_HAVE_COREAUDIO)
#include "audio/CoreAudioAudio.h"
#endif
#include "audio/NullAudio.h"
#include "audio/AudioDevices.h"
#include "audio/DeviceSettings.h"
#include "launchpad/LaunchpadIO.h"
#include "midi/MidiInput.h"
#include "midi/MidiPorts.h"
#include "launchpad/LaunchpadManager.h"
#ifdef SYNTH_TERMINAL_UI
#include "ui/InteractiveUI.h"
#include "ui/BundledFonts.h"
#endif
#include "ui/HeadlessUI.h"
#include "util/ShutdownSignal.h"
#include "Controller.h"
#include "util/StderrLogger.h"
#include "audio/OfflineRenderer.h"
#include "ambisonic/AmbisonicEncoding.h"
#include "cli/CommonOptions.h"
#include "util/Paths.h"

#include <fmt/format.h>
#include <cstring>
#include <filesystem>
#include <optional>
#include <signal.h>
#if defined(SYNTH_TERMINAL_UI) && !defined(_WIN32)
#include <termios.h>
#include <unistd.h>
#endif

#ifdef SYNTH_TERMINAL_UI
#include <cellui/Application.h>
#ifdef SYNTH_GTK_UI
#include <cellui/gtk/Window.h>
#endif
#endif
#include <cellui/Application.h>
#include <cellui/BackendChoice.h>
#include <cellui/SystemInfo.h>
#include "playback/RenderWorkers.h"
#include <cellui/Daemon.h>
#include <cellui/KeymapProfile.h>
#include <cellui/term/ImageEncoder.h>
#include <fmt/core.h>

using namespace std;

static void
printUsage() {
  fmt::print(
      "usage: synth [options] [song.xml]\n"
      "       synth --render out.wav [options] song.xml\n"
      "With no song, starts a new one: percussion and a group of two instruments.\n"
      "\n"
      "Audio:\n");
  printCommonOptionsUsage(stdout);
  fmt::print(
      "  --render FILE          render the song to a WAV file and exit\n"
      "  --playback-device NAME output device for this run (see --list-devices)\n"
      "  --capture-device NAME  input device for this run\n"
      "  --midi-input NAME      MIDI source for this run\n"
      "  --list-devices         print the devices that can be selected and exit\n"
      "  --null-audio           no sound device; blocks are paced by the clock\n"
      "  --period-frames N      frames per audio callback (default 256; 128 at 48 kHz is\n"
      "                         2.7 ms); the device may settle on a nearby size\n"
      "  --periods N            periods in the device's ring buffer (default 2)\n"
      "  --render-threads N     render the tracks ahead of the playhead on N worker threads,\n"
      "                         all but the selected one; the song is then heard one lead\n"
      "                         late and live playing keeps its short latency. Default auto,\n"
      "                         picked from the cores this process may use; 0 turns it off\n"
      "  --render-lead FRAMES   how far ahead (default 2048, rounded up to whole blocks)\n"
      "  --realtime-tracks N    for measuring: keep the first N tracks rendered at the playhead,\n"
      "                         as live playing on that many would (see docs/low-latency.md)\n"
      "\n"
      "User interface:\n"
      "  --ui MODE              auto, terminal, window, vulkan, line or headless (default auto);\n"
      "                         auto tries vulkan (a window on a GPU, in builds with it), window, terminal;\n"
      "                         line is a command prompt, edited where it stands on a\n"
      "                         terminal that can be addressed and plain elsewhere\n"
      "                         (TERM=dumb, a teleprinter, a pipe); terminal is any\n"
      "                         terminal, one that cannot be addressed included: there it\n"
      "                         is the plain prompt; CELLUI_PLATFORM names one too\n"
      "  --fullscreen           start the window fullscreen (--ui window)\n"
      "  --view VIEW            live, arrangement or rack: the view to start in (default live)\n"
      "  --keymap KEYMAP        gui or terminal: the key bindings to use instead of the\n"
      "                         display's own (the window uses gui, the terminal terminal)\n"
      "  --theme THEME          dark, light, ansi16 or ansi8 (default: from the terminal's colours)\n"
      "  --reduced-motion       no easing or pulsing (also SYNTH_REDUCED_MOTION=1)\n"
      "  --quality LEVEL        auto, full, economy, reduced, low or minimal\n"
      "  --cadence-divisor N    auto or a positive reference divisor (N or 1/N); graphical only\n"
      "  --pacer-log FILE       append a line per frame the terminal has taken in to FILE:\n"
      "                         time, bytes, the terminal's response delay, the bandwidth\n"
      "                         estimate, quality, bytes in flight, grade, sample\n"
      "  --dither METHOD        nearest, ordered or floyd-steinberg: Sixel image dithering\n"
      "                         (default ordered)\n"
      "\n"
      "Headless:\n"
      "  --autoplay             start the transport once running\n"
      "  --daemon               run headless, detached from the terminal\n"
      "  --log-file FILE        where a daemon's output goes\n"
      "  --pid-file FILE        where a daemon writes its process id\n"
      "\n"
      "  --help, -h             this text\n");
}

int main(int argc, char *argv[]) {
  // 48000, not 44100: the "default" ALSA device is commonly PipeWire's
  // ALSA-compat plugin, whose own graph runs at a fixed native rate
  // (48000 on a stock PipeWire install - see pipewire.conf's
  // default.clock.rate) - requesting 44100 forces an extra resample stage
  // in that plugin, adding latency (and a little quality loss) for no
  // benefit. --samplerate still overrides this.
  ChannelConfiguration channel_config(48000, kAmbisonicOrder); // default to the highest supported order
  CommonOptions common;                                        // --stereo, --legacy-binaural, --licenses, --render
  string theme_name = "dark";                                  // --theme dark|light|ansi16|ansi8: the terminal UI's colours
  bool theme_given = false;
  // --reduced-motion (or SYNTH_REDUCED_MOTION=1): no easing, no pulsing.
  bool reduced_motion = getenv("SYNTH_REDUCED_MOTION") != nullptr && strcmp(getenv("SYNTH_REDUCED_MOTION"), "0") != 0;
  cellui::BackendKind ui_kind = cellui::BackendKind::AUTO; // --ui auto|terminal|window|vulkan|line|headless: which platform the program runs on
  UI::View initial_view = UI::View::LIVE;                  // --view live|arrangement|rack: which view the UI starts in
  // --keymap gui|terminal: the keymap to use instead of the display's own.
  std::optional<cellui::KeymapProfile> keymap_profile;
  // --dither nearest|ordered|floyd-steinberg: how what has to meet the
  // terminal's palette (Sixel images) is dithered.
  auto dither = cellui::term::Dither::Method::ORDERED;
  // Independent rendering quality and graphical cadence pins.
  std::optional<cellui::QualityLevel> quality_pin;
  std::optional<cellui::CadenceDivisor> cadence_pin;
  // The saved audio/MIDI device choices; --capture-device/--playback-device/
  // --midi-input override them for this run only (`devices`), never the file
  // (`saved_devices`, what the Controller persists from).
  auto devices_path = defaultDeviceSettingsPath();
  auto saved_devices = loadDeviceSettings(devices_path);
  auto devices = saved_devices;
  bool list_devices = false; // --list-devices: print what can be selected and exit
  vector<string> input;
  bool fullscreen = false; // --fullscreen: the window fills the screen
  bool daemon = false;   // --daemon: --ui headless, detached from the terminal
  bool autoplay = false; // --autoplay: start the transport once running
  BufferRequest buffer_request; // --period-frames, --periods
  Controller::RenderBuffering render_buffering; // --render-threads/--render-lead
  render_buffering.threads = suggestedRenderWorkers(cellui::availableCoreCount());
  bool null_audio = false; // --null-audio: no sound device, blocks paced by the clock
  string log_file; // --log-file: where a daemon's stderr goes
  string pid_file; // --pid-file: where a daemon writes its pid

  for (int i = 1; i < argc; i++) {
    if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
      printUsage();
      return 0;
    } else if (parseCommonOption(argc, argv, i, common, channel_config)) {
    } else if (strcmp(argv[i], "--fullscreen") == 0) {
      fullscreen = true;
    } else if (strcmp(argv[i], "--view") == 0) {
      if (i + 1 < argc && strcmp(argv[i + 1], "live") == 0) initial_view = UI::View::LIVE;
      else if (i + 1 < argc && strcmp(argv[i + 1], "arrangement") == 0) initial_view = UI::View::ARRANGEMENT;
      else if (i + 1 < argc && strcmp(argv[i + 1], "rack") == 0)
        initial_view = UI::View::RACK;
      else {
        fmt::print(stderr, "--view requires 'live', 'arrangement' or 'rack'\n");
        exit(1);
      }
      i++;
    } else if (strcmp(argv[i], "--keymap") == 0) {
      if (i + 1 < argc && strcmp(argv[i + 1], "gui") == 0) keymap_profile = cellui::KeymapProfile::DESKTOP;
      else if (i + 1 < argc && strcmp(argv[i + 1], "terminal") == 0) keymap_profile = cellui::KeymapProfile::TERMINAL;
      else {
        fmt::print(stderr, "--keymap requires 'gui' or 'terminal'\n");
        exit(1);
      }
      i++;
    } else if (strcmp(argv[i], "--ui") == 0) {
      if (i + 1 >= argc || !cellui::parseBackendKind(argv[i + 1], ui_kind)) {
        fmt::print(stderr, "--ui requires 'auto', 'terminal', 'window', 'vulkan', 'line' or 'headless'\n");
        exit(1);
      }
      i++;
    } else if (strcmp(argv[i], "--quality") == 0) {
      if (i + 1 >= argc || !cellui::parseQualityLevel(argv[i + 1], quality_pin)) {
        fmt::print(stderr, "--quality requires auto, full, economy, reduced, low or minimal\n");
        exit(1);
      }
      i++;
    } else if (strcmp(argv[i], "--cadence-divisor") == 0) {
      if (i + 1 >= argc || !cellui::parseCadenceDivisor(argv[i + 1], cadence_pin)) {
        fmt::print(stderr, "--cadence-divisor requires auto or a positive divisor (N or 1/N)\n");
        exit(1);
      }
      i++;
    } else if (strcmp(argv[i], "--link-class") == 0) {
      fmt::print(stderr, "--link-class was replaced by --quality and --cadence-divisor\n");
      exit(1);
    } else if (strcmp(argv[i], "--pacer-log") == 0) {
      if (i + 1 >= argc) {
        fmt::print(stderr, "--pacer-log requires a file name\n");
        exit(1);
      }
#ifdef _WIN32
      _putenv_s("SYNTH_PACER_LOG", argv[i + 1]);
#else
      setenv("SYNTH_PACER_LOG", argv[i + 1], 1);
#endif
      i++;
    } else if (strcmp(argv[i], "--dither") == 0) {
      if (i + 1 >= argc || !cellui::term::Dither::byName(argv[i + 1], dither)) {
        fmt::print(stderr, "--dither requires 'nearest', 'ordered' or 'floyd-steinberg'\n");
        exit(1);
      }
      i++;
    } else if (strcmp(argv[i], "--theme") == 0) {
      Theme probe;
      if (i + 1 >= argc || !Theme::byName(argv[i + 1], probe)) {
        fmt::print(stderr, "--theme requires 'dark', 'light', 'ansi16' or 'ansi8'\n");
        exit(1);
      }
      theme_name = argv[i + 1];
      theme_given = true;
      i++;
    } else if (strcmp(argv[i], "--reduced-motion") == 0) {
      reduced_motion = true;
    } else if (strcmp(argv[i], "--daemon") == 0) {
      daemon = true;
    } else if (strcmp(argv[i], "--autoplay") == 0) {
      autoplay = true;
    } else if (strcmp(argv[i], "--period-frames") == 0 || strcmp(argv[i], "--periods") == 0) {
      bool frames = strcmp(argv[i], "--period-frames") == 0;
      int value = i + 1 < argc ? atoi(argv[i + 1]) : 0;
      if (value < (frames ? 16 : 2) || value > (frames ? 16384 : 16)) {
        fmt::print(stderr, "{} wants {}\n", argv[i], frames ? "a number of frames, 16 to 16384" : "a number of periods, 2 to 16");
        exit(1);
      }
      if (frames) buffer_request.period_frames = static_cast<size_t>(value);
      else buffer_request.periods = value;
      i++;
    } else if (strcmp(argv[i], "--render-threads") == 0 || strcmp(argv[i], "--render-lead") == 0) {
      bool threads = strcmp(argv[i], "--render-threads") == 0;
      int value = i + 1 < argc ? atoi(argv[i + 1]) : -1;
      if (threads && i + 1 < argc && strcmp(argv[i + 1], "auto") == 0) value = suggestedRenderWorkers(cellui::availableCoreCount());
      if (value < (threads ? 0 : 1) || value > (threads ? 64 : 1 << 20)) {
        fmt::print(stderr, "{} wants {}\n", argv[i], threads ? "a number of threads, 0 to 64, or auto" : "a number of frames");
        exit(1);
      }
      (threads ? render_buffering.threads : render_buffering.lead_frames) = value;
      i++;
    } else if (strcmp(argv[i], "--realtime-tracks") == 0) {
      int value = i + 1 < argc ? atoi(argv[i + 1]) : -1;
      if (value < 0 || value > 64) {
        fmt::print(stderr, "--realtime-tracks wants a number of tracks, 0 to 64\n");
        exit(1);
      }
      render_buffering.realtime_tracks = value;
      i++;
    } else if (strcmp(argv[i], "--null-audio") == 0) {
      null_audio = true;
    } else if (strcmp(argv[i], "--log-file") == 0 || strcmp(argv[i], "--pid-file") == 0) {
      bool is_log = strcmp(argv[i], "--log-file") == 0;
      if (i + 1 >= argc) {
	fmt::print(stderr, "{} requires a file name\n", argv[i]);
	exit(1);
      }
      (is_log ? log_file : pid_file) = argv[++i];
    } else if (strcmp(argv[i], "--capture-device") == 0 || strcmp(argv[i], "--playback-device") == 0 ||
               strcmp(argv[i], "--midi-input") == 0) {
      if (i + 1 >= argc) {
        fmt::print(stderr, "{} requires a name (see --list-devices)\n", argv[i]);
        exit(1);
      }
      string * target = strcmp(argv[i], "--capture-device") == 0 ? &devices.capture : strcmp(argv[i], "--playback-device") == 0 ? &devices.playback
                                                                                                                                : &devices.midi_input;
      *target = argv[++i];
    } else if (strcmp(argv[i], "--list-devices") == 0) {
      list_devices = true;
    } else if (argv[i][0] == '-') {
      fmt::print(stderr, "invalid parameter {} (see --help)\n", argv[i]);
      exit(1);
    } else {
      input.push_back(argv[i]);
    }
  }

  if (common.show_licenses) {
    printLicenses();
    return 0;
  }

  if (list_devices) {
#if defined(SYNTH_HAVE_ALSA)
    fmt::print("{}\n", pipeWireAvailable() ? "Audio devices (PipeWire):" : "Audio devices (ALSA - PipeWire not available):");
#elif defined(_WIN32)
    fmt::print("Audio devices (Windows audio):\n");
#elif defined(SYNTH_HAVE_COREAUDIO)
    fmt::print("Audio devices (Core Audio):\n");
#else
    fmt::print("Audio devices (none: this build has no sound output):\n");
#endif
    auto print = [](const char * heading, const char * flag, const auto & entries) {
      fmt::print("\n{}:\n", heading);
      for (auto & entry : entries) {
        fmt::print("  {}\n      {} \"{}\"\n", entry.label, flag, entry.name.empty() ? "default" : entry.name);
      }
    };
    print("Inputs", "--capture-device", listCaptureDevices());
    print("Outputs", "--playback-device", listPlaybackDevices());
    fmt::print("\nMIDI inputs:\n");
    for (auto & source : listMidiSources()) fmt::print("  {}\n      --midi-input \"{}\"\n", source.label, source.spec);
    fmt::print("\nSelections made in the program are saved in {}\n", devices_path.empty() ? "(no config directory)" : devices_path);
    return 0;
  }

  if (!common.render_path.empty()) {
    // Offline render never touches a real audio device (see the --render
    // section of CLAUDE.md), so there's nothing to negotiate - channel_config
    // stays exactly as requested.
    if (input.empty()) {
      fmt::print(stderr, "--render requires a song file\n");
      exit(1);
    }
    auto controller = make_shared<Controller>(channel_config);
    applyCommonOptions(common, *controller);
    // Song::open() already printed the actual reason (missing file,
    // invalid XML, malformed command data, ...) to stderr - no separate
    // message here, which used to unconditionally claim "not found"
    // regardless of which of those it actually was.
    if (!controller->openSong(input.front())) exit(1);
    return renderSongToWav(*controller, channel_config, common.render_path) ? 0 : 1;
  }

  if ((!log_file.empty() || !pid_file.empty()) && !daemon) {
    fmt::print(stderr, "--log-file and --pid-file require --daemon\n");
    exit(1);
  }

  // The platform, chosen before a daemon detaches (it has no terminal then): an explicit request
  // (--ui, --daemon, CELLUI_PLATFORM) stands, else cellui's rules (BackendChoice.h).
  cellui::BackendKind requested = ui_kind;
  if (daemon) {
    if (requested != cellui::BackendKind::AUTO && requested != cellui::BackendKind::HEADLESS) {
      fmt::print(stderr, "--daemon runs headless; it cannot be combined with --ui {}\n", cellui::backendName(requested));
      exit(1);
    }
    requested = cellui::BackendKind::HEADLESS;
  } else if (requested == cellui::BackendKind::AUTO) {
    bool understood = true;
    requested = cellui::platformFromEnvironment(&understood);
    if (!understood) {
      fmt::print(stderr, "CELLUI_PLATFORM must be 'auto', 'terminal', 'window', 'vulkan', 'line' or 'headless'\n");
      exit(1);
    }
  }
  const cellui::PlatformSelection platform = cellui::selectPlatform(requested, cellui::probeBackendEnvironment());
  // No screen: the song plays and the program is its commands (HeadlessUI).
  const bool screenless = platform.kind == cellui::BackendKind::HEADLESS || platform.kind == cellui::BackendKind::LINE;

  // Detach before any thread or audio handle exists - fork() only carries
  // the calling thread over. Returns in the daemon process only; the
  // original exits once startup finishes or fails (cellui's run() says it is up).
  if (daemon) {
    std::string daemon_error;
    if (!cellui::daemonize(log_file, pid_file, &daemon_error)) {
      fmt::print(stderr, "{}\n", daemon_error);
      exit(1);
    }
  }

  StderrLogger logger;

  // Initialize the real audio device *before* constructing Controller/
  // Player: AlsaAudio::initialize() can negotiate a different sample rate
  // than requested (see AlsaAudio.cpp), and every sample-rate-dependent
  // computation downstream (tempo/row duration, oscillator/SF2 pitch, ...)
  // needs to be built against whatever the device actually agreed to -
  // Controller copies channel_config at construction time, so this has to
  // happen first, not be patched up after the fact.
  unique_ptr<AudioAPI> audio_device;
  if (null_audio) {
    audio_device = make_unique<NullAudio>(channel_config.getAudioOutSampleRate(), channel_config.getDeviceChannels(), buffer_request.period_frames, buffer_request.periods);
  } else {
#ifdef _WIN32
    auto device = make_unique<WasapiAudio>(channel_config.getAudioOutSampleRate(), channel_config.getDeviceChannels());
    (void)buffer_request; // WASAPI shared mode picks its own block size
#elif defined(SYNTH_HAVE_ALSA)
    auto device = make_unique<AlsaAudio>(channel_config.getAudioOutSampleRate(), channel_config.getDeviceChannels(), buffer_request);
#elif defined(SYNTH_HAVE_COREAUDIO)
    auto device = make_unique<CoreAudioAudio>(channel_config.getAudioOutSampleRate(), channel_config.getDeviceChannels(), buffer_request);
#else
    fmt::print(stderr, "This build has no sound output; use --null-audio\n");
    exit(1);
#endif
#if defined(_WIN32) || defined(SYNTH_HAVE_ALSA) || defined(SYNTH_HAVE_COREAUDIO)
    device->initialize(logger, devices);
    audio_device = std::move(device);
#endif
  }
  AudioAPI & audio = *audio_device;
  channel_config.setAudioOutSampleRate(audio.getFrequency());

  auto controller = make_shared<Controller>(channel_config);
  controller->setDeviceSettings(saved_devices, devices_path);
  applyCommonOptions(common, *controller);
  controller->setRenderBuffering(render_buffering);

  if (!input.empty()) {
    // Every positional argument opens its own buffer (openSong() switches
    // the active buffer to whichever it just opened/found, without closing
    // any buffer already open - see Controller::addBuffer()), so multiple
    // files on the command line land as multiple open buffers, the last one
    // ending up active. Mainly useful for testing multi-buffer behavior
    // without going through the UI's own buffer-switching commands.
    for (const auto & path : input) {
      // Song::open() already printed the actual reason - see the --render
      // path's own comment above.
      if (!controller->openSong(path)) exit(1);
    }
  } else {
    // No file given on the command line: the default song.
    controller->switchToBuffer(controller->freshBufferName());
  }

  auto midi = createMidiInput(logger);
  midi->setSource(devices.midi_input, logger);

  LaunchpadIO launchpad_io(createMidiPortBackend());
  launchpad_io.initialize(logger);
  LaunchpadManager launchpad_manager;

#if 0
  if (!setlocale(LC_ALL, "")) {
    fmt::print(stderr, "Couldn't set locale\n");
    exit(1);
  }
#endif
   
  if (screenless) {
    if (cadence_pin) {
      fmt::print(stderr, "--cadence-divisor requires a graphical display\n");
      return 1;
    }
    cellui::ApplicationOptions headless_options;
    headless_options.ui = requested;  // what was asked, so `info` can say why this platform
    headless_options.title = "synth";
    std::string headless_error;
    auto headless_app = cellui::Application::open(std::move(headless_options), &headless_error);
    if (!headless_app) {
      fmt::print(stderr, "Cannot start: {}\n", headless_error);
      return 1;
    }
    HeadlessUI ui(*headless_app);
    ui.setAutoplay(autoplay);
    ui.initialize(controller);
    ui.start(audio, *midi, launchpad_io, launchpad_manager);
    return 0;
  }

#ifndef SYNTH_TERMINAL_UI
  (void)ui_kind;
  (void)initial_view;
  (void)keymap_profile;
  (void)theme_name;
  (void)theme_given;
  (void)reduced_motion;
  (void)dither;
  fmt::print(stderr, "This build has no terminal UI; use --ui headless\n");
  return 1;
#else
  // The display is cellui's to open: the window or the terminal, as --ui asks, and `auto` picks.
  // Before the display is opened: the window toolkit reads the installed fonts once.
  if (!bundled_fonts::add()) fmt::print(stderr, "The bundled music font was not found; some note names may not draw\n");
  cellui::ApplicationOptions app_options;
  app_options.ui = ui_kind;
  app_options.title = "synth";
  app_options.dither = dither;
  app_options.styles = std::make_unique<StyleProvider>();
  std::string ui_error;
  auto app = cellui::Application::open(std::move(app_options), &ui_error);
  if (app && !app->hasScreen()) {
    ui_error = "no screen could be opened and the terminal cannot be addressed; try --ui headless or --ui line";
    app.reset();
  }
  if (!app) {
    fmt::print(stderr, "Cannot start the UI: {}\n", ui_error);
    return 1;
  }
  cellui::Backend * backend = &app->backend();
  if (const std::string what = backend->description(); !what.empty()) fmt::print(stderr, "Display: {}\n", what);
  if (cadence_pin && backend->linkStatus().cadence.kind != cellui::PresentationKind::GRAPHICAL) {
    fmt::print(stderr, "--cadence-divisor requires a graphical display\n");
    return 1;
  }
  // Without --theme, the colours follow the backend's own: light on a
  // light background.
  bool light = app->light();
  [[maybe_unused]] cellui::BackendKind chosen = app->kind();

  // After the backend is up, so these replace its handlers for the
  // termination signals: a SIGTERM/SIGHUP then ends the main loop and
  // unwinds normally (the terminal gets restored, Launchpad LEDs get
  // cleared) instead of the process being killed.
  installShutdownSignalHandlers();

  if (!theme_given) {
    // A terminal of 16 or 8 colours gets a theme made of them; any other the modern look, by its background.
    int palette = backend->display().palette_colours;
    theme_name = palette == 16 ? "ansi16" : palette == 8 ? "ansi8"
                                        : light          ? "light"
                                                         : "dark";
  }
  InteractiveUI ui(*app);
  ui.setAutoplay(autoplay);
  ui.setInitialView(initial_view);
  if (keymap_profile) ui.setKeymapProfile(*keymap_profile);
  if (quality_pin) ui.setQualityPin(quality_pin);
  if (cadence_pin) ui.setCadencePin(cadence_pin);
  ui.setTheme(theme_name);
  ui.setReducedMotion(reduced_motion);
  if (fullscreen && !ui.setFullscreen(true)) fmt::print(stderr, "--fullscreen needs --ui window; ignored\n");
  ui.initialize(controller);
  ui.start(audio, *midi, launchpad_io, launchpad_manager);

#ifdef SYNTH_GTK_UI
  // SYNTH_WINDOW_STATS=<file>: how long the window's frames took to draw.
  if (chosen == cellui::BackendKind::WINDOW) {
    if (const char * stats_path = getenv("SYNTH_WINDOW_STATS")) {
      const auto & stats = static_cast<cellui::gtk::Window &>(*backend).stats();
      if (FILE * f = fopen(stats_path, "a")) {
        double n = static_cast<double>(std::max<size_t>(stats.frames, 1));
        fmt::print(f, "frames={} ticks={} late_ticks={} draw_ms_mean={:.2f} draw_ms_max={:.2f} raster_ms_mean={:.2f} raster_ms_max={:.2f}\n", stats.frames, stats.ticks,
                   stats.late_ticks, stats.draw_ms_total / n, stats.draw_ms_max, stats.raster_ms_total / n, stats.raster_ms_max);
        fclose(f);
      }
    }
  }
#endif

  return ui.exitStatus();
#endif
}
