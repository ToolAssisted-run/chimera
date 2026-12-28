# Chimera's window (issue 142). Two parts:
#   viewmodel/  the state and actions behind each window, in plain C++ with no
#               Qt, over the engine's C interface. Scripts, the MCP server and
#               the tests drive these.
#   qt/         the Qt Quick window: QML for layout and bindings, a generic
#               adapter from any view model to QML, and the items that draw
#               the picture and the piano roll.

vm_inc = include_directories('viewmodel/include')
# the engine's miniz, a copy of the view models' own: a bug report's zip is
# deflated, as Chimera's is. Hidden, so the copy never stands in for the
# engine's own in a program that has both.
vm_miniz = static_library(
  'vm_miniz',
  '../../extern/miniz/miniz.c',
  c_args: ['-DMINIZ_NO_ZLIB_COMPATIBLE_NAMES'],
  gnu_symbol_visibility: 'hidden',
  pic: true,
)
# the build's commit and its time, read again at every build, as Chimera's are
ui_build_h = vcs_tag(
  command: ['git', '-C', repo_root, 'log', '-1', '--format=%H %ct'],
  input: 'viewmodel/src/ui_build.h.in',
  output: 'ui_build.h',
  replace_string: '@BUILD@',
  fallback: 'unknown 0',
)
vm_lib = static_library(
  'chimera-vm',
  [
    ui_build_h,
    'viewmodel/src/view_model.cpp',
    'viewmodel/src/tr.cpp',
    'viewmodel/src/issue_report.cpp',
    'viewmodel/src/mcp_vm.cpp',
    'viewmodel/src/input_log.cpp',
    'viewmodel/src/bindings.cpp',
    'viewmodel/src/json.cpp',
    'viewmodel/src/session_vm.cpp',
    'viewmodel/src/recovery_folder.cpp',
    'viewmodel/src/session_tastudio_project.cpp',
    'viewmodel/src/piano_roll_vm.cpp',
    'viewmodel/src/gamepads.cpp',
    'viewmodel/src/sound.cpp',
    'viewmodel/src/lua_bridge.cpp',
    'viewmodel/src/lua_libraries.cpp',
    'viewmodel/src/lua_strings.cpp',
    'viewmodel/src/ram_search_vm.cpp',
    'viewmodel/src/settings_vm.cpp',
    'viewmodel/src/lua_console_vm.cpp',
    'viewmodel/src/tool_windows_vm.cpp',
    'viewmodel/src/branches_vm.cpp',
    'viewmodel/src/firmware.cpp',
    'viewmodel/src/suggestion.cpp',
    'viewmodel/src/european_clock.cpp',
    'viewmodel/src/process_stamp.cpp',
    'viewmodel/src/crash_notes.cpp',
    'viewmodel/src/compiled_code.cpp',
    'viewmodel/src/customize_vm.cpp',
    'viewmodel/src/messages_vm.cpp',
    'viewmodel/src/display_vm.cpp',
    'viewmodel/src/paths_vm.cpp',
    'viewmodel/src/firmware_vm.cpp',
    'viewmodel/src/config_files_vm.cpp',
    'viewmodel/src/data_folder_vm.cpp',
    'viewmodel/src/precompiled_vm.cpp',
    'viewmodel/src/script_vm.cpp',
    'viewmodel/src/idle_eye.cpp',
    'viewmodel/src/subprocess.cpp',
    'viewmodel/src/nut_muxer.cpp',
    'viewmodel/src/h264_blocks.cpp',
    'viewmodel/src/encoder_vm.cpp',
    'viewmodel/src/host_input_vm.cpp',
    'viewmodel/src/game_vm.cpp',
    'viewmodel/src/forms_vm.cpp',
    'viewmodel/src/sha256.cpp',
    'viewmodel/src/comm_vm.cpp',
    'viewmodel/src/sql_vm.cpp',
    'viewmodel/src/core_tool_vm.cpp',
    'viewmodel/src/core_window_vm.cpp',
    'viewmodel/src/macro_tool_vm.cpp',
    'viewmodel/src/cores_vm.cpp',
    'viewmodel/src/branch_state.cpp',
    'viewmodel/src/watch_values.cpp',
    'viewmodel/src/settings_form.cpp',
    'viewmodel/src/new_project_vm.cpp',
    'viewmodel/src/hex_editor_vm.cpp',
    'viewmodel/src/controls_vm.cpp',
    'viewmodel/src/hotkeys_vm.cpp',
    'viewmodel/src/themes_vm.cpp',
    'viewmodel/src/ram_watch_vm.cpp',
    'viewmodel/src/config_store.cpp',
    'viewmodel/src/config_names.cpp',
    'viewmodel/src/help_vm.cpp',
    'viewmodel/src/media_maker_vm.cpp',
    'viewmodel/src/cache_manager_vm.cpp',
  ],
  include_directories: [vm_inc, engine_inc, include_directories('../../extern/lua'), include_directories('../../extern/sqlite3/sqlite3')],
  dependencies: [thread_dep, dl_dep],
  override_options: ['cpp_std=c++20'],
  pic: true,
)
vm_dep = declare_dependency(
  link_with: [vm_lib, vm_miniz, chimera_shared, lua54, e_sqlite3_lib],
  include_directories: [vm_inc, engine_inc],
  # iconv is a library of its own on macOS (in libc on Linux and mingw's static one)
  dependencies: [thread_dep] + (host_macos ? [cc.find_library('iconv')] : []),
)

test_vm = executable(
  'test_vm',
  'viewmodel/tests/test_vm.cpp',
  dependencies: [vm_dep],
  cpp_args: ['-UNDEBUG'],
  override_options: ['cpp_std=c++20'],
  build_by_default: true,
)
# the sound output when its device is lost: OpenAL Soft's wave writer into a
# named pipe the test closes and opens again (issue 718). Not a test on
# Windows, which has no named pipes of that kind: its test runner
# (tools/run-tests.py) counts any exit but 0 as a failure
test_sound_device = executable(
  'test-sound-device',
  'viewmodel/tests/test_sound_device.cpp',
  dependencies: [vm_dep],
  cpp_args: ['-UNDEBUG'],
  override_options: ['cpp_std=c++20'],
  build_by_default: true,
)
if host_machine.system() != 'windows'
  test('sound device', test_sound_device, timeout: 60)
endif
# the contract between Chimera and the core packages it is given: its rules on
# packages made up here, and every package in build/Cores (a core's CI runs it
# on its own package: CHIMERA_CORES_DIR=<folder> test-packages)
test_packages = executable(
  'test-packages',
  'viewmodel/tests/test_packages.cpp',
  dependencies: [vm_dep],
  cpp_args: ['-UNDEBUG'],
  override_options: ['cpp_std=c++20'],
  build_by_default: true,
)
test('package rules', test_packages, args: ['--self'])
test('installed packages', test_packages, args: [repo_root / 'build/Cores'])
# The packages and the project below are made from build/Cores/synth-box.chimeraCore,
# which tests/synth/build-package.sh makes after a build: they are made when a
# test that names them runs, not with every build (a fresh checkout's first
# build has no synth package yet).
# a second core that takes the synthetic core's files, for choosing between them
synth_again = custom_target(
  'synth-again',
  output: 'synth-again.chimeraCore',
  command: [find_program('python3'), files('viewmodel/tests/renamed-package.py'),
    repo_root / 'build/Cores/synth-box.chimeraCore', 'Synth Again', '@OUTPUT@'],
  build_always_stale: true,
  build_by_default: false,
)
# a package of two machines with declared slots, for New Project
synth_slots = custom_target(
  'synth-slots',
  output: 'synth-slots.chimeraCore',
  command: [find_program('python3'), files('viewmodel/tests/slots-package.py'),
    repo_root / 'build/Cores/synth-box.chimeraCore', '@OUTPUT@'],
  build_always_stale: true,
  build_by_default: false,
)
# a firmware that declares the hash of its original file, in a core that is
# not a game and in one that is
logo_firmware = '[{"id": "logo", "display": "The logo", "name": "logo.bin", "sha1": "CE31CFD83A86A850B5B110A3AC05B634F186C1F1", "required": true}]'
synth_hashed = custom_target(
  'synth-hashed',
  output: 'synth-hashed.chimeraCore',
  command: [find_program('python3'), files('viewmodel/tests/renamed-package.py'),
    repo_root / 'build/Cores/synth-box.chimeraCore', 'Synth Hashed', '@OUTPUT@', '', logo_firmware],
  build_always_stale: true,
  build_by_default: false,
)
# a firmware that names its known dumps and takes any other file of its size
# as the person's own ("acceptAny", user-decided 2026-12-04): "the original
# logo" and "the revised logo!" are known, any other 17 bytes are the person's
any_firmware = '[{"id": "logo", "display": "The logo", "name": "logo.bin", "size": 17, "label": "Original logo", "acceptAny": true, "sha1": "CE31CFD83A86A850B5B110A3AC05B634F186C1F1", "sha1s": [{"sha1": "5C7889207533BAC87AC53F27CE8CBCD6CC1FE1D3", "label": "Revised logo"}], "required": true}]'
synth_any = custom_target(
  'synth-any',
  output: 'synth-any.chimeraCore',
  command: [find_program('python3'), files('viewmodel/tests/renamed-package.py'),
    repo_root / 'build/Cores/synth-box.chimeraCore', 'Synth Any', '@OUTPUT@', '', any_firmware],
  build_always_stale: true,
  build_by_default: false,
)
# a controller with a second player, keyboard keys and a console button
more_buttons = '["P2 A", "P2 B", "Power", "Key A", "Key B", "Key C", "Key D", "Key E", "Key F", "Key G", "Key H", "Key I", "Key J", "Key K", "Key L", "Key M", "Key N", "Key O", "Key P", "Key Q", "Key R", "Key S", "Key T", "Key U", "Key V", "Key W", "Key X", "Key Y", "Key Z", "Key 0", "Key 1", "Key 2", "Key 3", "Key 4", "Key 5", "Key 6", "Key 7", "Key 8", "Key 9"]'
synth_keys = custom_target(
  'synth-keys',
  output: 'synth-keys.chimeraCore',
  command: [find_program('python3'), files('viewmodel/tests/renamed-package.py'),
    repo_root / 'build/Cores/synth-box.chimeraCore', 'Synth Keys', '@OUTPUT@', '', '', '', more_buttons, '', '', '',
    # its players declared, Power given to player 2: the core says whose a control is, not its name
    '{"Power": 2}'],
  build_always_stale: true,
  build_by_default: false,
)
# a game core that needs no firmware, for the Game menu
# ten releases of one firmware, each pinned by its hash, for the Firmware window's
# releases shown only when on hand (a release is "bios rel NN", 11 bytes)
bios_releases = '[{"id": "bios", "display": "Synth BIOS", "label": "v01", "size": 11, "sha1": "444D8D5C7C6427A941F9906A2D44082967BDE98E", "required": true}, {"id": "bios", "display": "Synth BIOS", "label": "v02", "size": 11, "sha1": "102BF07EB78D59FB0CC16FABEE0979DA2CD440B7", "required": true}, {"id": "bios", "display": "Synth BIOS", "label": "v03", "size": 11, "sha1": "AE71FDD67F43A8C1E74F3E70141C2B45168C3FB6", "required": true}, {"id": "bios", "display": "Synth BIOS", "label": "v04", "size": 11, "sha1": "6A2CE8F5C5383505614052D817CE6C60D3DD3E03", "required": true}, {"id": "bios", "display": "Synth BIOS", "label": "v05", "size": 11, "sha1": "10558C2BC8A1F4DBAE702864F80B790774E0C89E", "required": true}, {"id": "bios", "display": "Synth BIOS", "label": "v06", "size": 11, "sha1": "A593A76AE19439D2849DCEDCE9A1940B50F507D7", "required": true}, {"id": "bios", "display": "Synth BIOS", "label": "v07", "size": 11, "sha1": "E8ACBD4E69F007361237ED95A1F9275519EF1E78", "required": true}, {"id": "bios", "display": "Synth BIOS", "label": "v08", "size": 11, "sha1": "82B46AA791D1A44FDD3264C53538E0CB0AE977FB", "required": true}, {"id": "bios", "display": "Synth BIOS", "label": "v09", "size": 11, "sha1": "41DEFEBBB5CF7B7BCC676CD965D6C2D6E8F25BFD", "required": true}, {"id": "bios", "display": "Synth BIOS", "label": "v10", "size": 11, "sha1": "AF94B35ECFFF546BBA669623E5DAE616DC6C5401", "required": true}]'
synth_bios = custom_target(
  'synth-bios',
  output: 'synth-bios.chimeraCore',
  command: [find_program('python3'), files('viewmodel/tests/renamed-package.py'),
    repo_root / 'build/Cores/synth-box.chimeraCore', 'Synth Bios', '@OUTPUT@', '', bios_releases],
  build_always_stale: true,
  build_by_default: false,
)
synth_plain_game = custom_target(
  'synth-plain-game',
  output: 'synth-plain-game.chimeraCore',
  command: [find_program('python3'), files('viewmodel/tests/renamed-package.py'),
    repo_root / 'build/Cores/synth-box.chimeraCore', 'Synth Plain Game', '@OUTPUT@', 'game'],
  build_always_stale: true,
  build_by_default: false,
)
synth_game = custom_target(
  'synth-game',
  output: 'synth-game.chimeraCore',
  command: [find_program('python3'), files('viewmodel/tests/renamed-package.py'),
    repo_root / 'build/Cores/synth-box.chimeraCore', 'Synth Game', '@OUTPUT@', 'game', logo_firmware,
    '2026-10-18T16:35:00Z'],
  build_always_stale: true,
  build_by_default: false,
)
# a core that compiles a game's code before a project is made, as RPCS3's (the
# synthetic core's compile session: six modules, a share a session)
synth_compile = custom_target(
  'synth-compile',
  output: 'synth-compile.chimeraCore',
  command: [find_program('python3'), files('viewmodel/tests/renamed-package.py'),
    repo_root / 'build/Cores/synth-box.chimeraCore', 'Synth Compile', '@OUTPUT@', '', '', '', '', 'precompile'],
  build_always_stale: true,
  build_by_default: false,
)
# a core that declares no virtual size and has room for a wider picture than it
# draws, as Ruffle's: its picture is shown at its own shape
synth_square = custom_target(
  'synth-square',
  output: 'synth-square.chimeraCore',
  command: [find_program('python3'), files('viewmodel/tests/renamed-package.py'),
    repo_root / 'build/Cores/synth-box.chimeraCore', 'Synth Square', '@OUTPUT@', '', '', '', '', '', 'square'],
  build_always_stale: true,
  build_by_default: false,
)
# a core that says it mixes its sound at 48000 Hz, heard at 44100 (issue 372)
synth_48k = custom_target(
  'synth-48k',
  output: 'synth-48k.chimeraCore',
  command: [find_program('python3'), files('viewmodel/tests/renamed-package.py'),
    repo_root / 'build/Cores/synth-box.chimeraCore', 'Synth 48k', '@OUTPUT@', '', '', '', '', '', '', '48000'],
  build_always_stale: true,
  build_by_default: false,
)
# a controller wider than the 64 buttons one number carries: 80 keys after
# the synthetic core's eight (issue 411)
wide_buttons = '["Key 01", "Key 02", "Key 03", "Key 04", "Key 05", "Key 06", "Key 07", "Key 08", "Key 09", "Key 10", "Key 11", "Key 12", "Key 13", "Key 14", "Key 15", "Key 16", "Key 17", "Key 18", "Key 19", "Key 20", "Key 21", "Key 22", "Key 23", "Key 24", "Key 25", "Key 26", "Key 27", "Key 28", "Key 29", "Key 30", "Key 31", "Key 32", "Key 33", "Key 34", "Key 35", "Key 36", "Key 37", "Key 38", "Key 39", "Key 40", "Key 41", "Key 42", "Key 43", "Key 44", "Key 45", "Key 46", "Key 47", "Key 48", "Key 49", "Key 50", "Key 51", "Key 52", "Key 53", "Key 54", "Key 55", "Key 56", "Key 57", "Key 58", "Key 59", "Key 60", "Key 61", "Key 62", "Key 63", "Key 64", "Key 65", "Key 66", "Key 67", "Key 68", "Key 69", "Key 70", "Key 71", "Key 72", "Key 73", "Key 74", "Key 75", "Key 76", "Key 77", "Key 78", "Key 79", "Key 80"]'
synth_wide = custom_target(
  'synth-wide',
  output: 'synth-wide.chimeraCore',
  command: [find_program('python3'), files('viewmodel/tests/renamed-package.py'),
    repo_root / 'build/Cores/synth-box.chimeraCore', 'Synth Wide', '@OUTPUT@', '', '', '', wide_buttons],
  build_always_stale: true,
  build_by_default: false,
)
# a package that names the controls TAStudio shows at first (issue 544)
synth_shown = custom_target(
  'synth-shown',
  output: 'synth-shown.chimeraCore',
  command: [find_program('python3'), files('viewmodel/tests/renamed-package.py'),
    repo_root / 'build/Cores/synth-box.chimeraCore', 'Synth Shown', '@OUTPUT@', '', '', '', '', '', '', '', '', '["P1 A", "P1 Start"]'],
  build_always_stale: true,
  build_by_default: false,
)
# a core whose package says its states load in a later session though a GPU drew them
synth_kept = custom_target(
  'synth-kept',
  output: 'synth-kept.chimeraCore',
  command: [find_program('python3'), files('viewmodel/tests/renamed-package.py'),
    repo_root / 'build/Cores/synth-box.chimeraCore', 'Synth Kept', '@OUTPUT@', '', '', '', '', '', '', '', '', '', '{"greenzoneSurvivesReload": true}'],
  build_always_stale: true,
  build_by_default: false,
)
# a controller with devices that are not plugged in: the core says, through IsButtonActive and IsAxisActive,
# that the first ten buttons and the first analog control are the machine's (issue 635)
synth_unplugged = custom_target(
  'synth-unplugged',
  output: 'synth-unplugged.chimeraCore',
  command: [find_program('python3'), files('viewmodel/tests/renamed-package.py'),
    repo_root / 'build/Cores/synth-box.chimeraCore', 'Synth Unplugged', '@OUTPUT@', '', '', '', '["P2 A", "P2 B", "Power", "Key A", "Key B"]',
    '', '', '', '', '', '',
    '{"axes": [{"name": "P1 Dial", "min": -100, "max": 100, "neutral": 0, "header": "Dl"}, {"name": "P2 Dial", "min": -100, "max": 100, "neutral": 0, "header": "D2"}], "activeButtons": 10, "activeAxes": 1}'],
  build_always_stale: true,
  build_by_default: false,
)
# a game core whose projects hold no file: the game is its firmware, as
# OpenSamurai's and open4Dboxing's are, for the name such a project is known
# by (issue 705)
synth_nofile = custom_target(
  'synth-nofile',
  output: 'synth-nofile.chimeraCore',
  command: [find_program('python3'), files('viewmodel/tests/renamed-package.py'),
    repo_root / 'build/Cores/synth-box.chimeraCore', 'Synth NoFile', '@OUTPUT@', 'game',
    '[{"id": "rom", "display": "The game", "name": "gridWalker.testrom", "required": true}]',
    '', '', '', '', '', '', '', '', '', '{"romFile": "nogame"}', '{"slots": []}'],
  build_always_stale: true,
  build_by_default: false,
)
# a core that does not start with a setting (startTrouble: 1 refused, 2 stopped,
# 3 never coming back; 4 needs a firmware file): new settings that do not
# start, and the machine started again with the ones it had (user-decided, 2026-12-02)
trouble_setting = '[{"name": "startTrouble", "display": "setting.initfillbyte", "description": "setting.initfillbyte.about", "type": "int", "min": 0, "max": 4, "default": 0}]'
trouble_firmware = '[{"id": "logo", "display": "The logo", "name": "logo.bin", "sha1": "CE31CFD83A86A850B5B110A3AC05B634F186C1F1", "requiredWhen": {"setting": "startTrouble", "is": 4}}]'
synth_trouble = custom_target(
  'synth-trouble',
  output: 'synth-trouble.chimeraCore',
  command: [find_program('python3'), files('viewmodel/tests/renamed-package.py'),
    repo_root / 'build/Cores/synth-box.chimeraCore', 'Synth Trouble', '@OUTPUT@', '', trouble_firmware, '', '', '', '', '', '', '', '', '', '', '',
    trouble_setting],
  build_always_stale: true,
  build_by_default: false,
)
# a core whose projects keep save data, in two slots named as cores name
# them, and memory of another kind, for what a bug report takes (issue 719)
synth_saves = custom_target(
  'synth-saves',
  output: 'synth-saves.chimeraCore',
  command: [find_program('python3'), files('viewmodel/tests/renamed-package.py'),
    repo_root / 'build/Cores/synth-box.chimeraCore', 'Synth Saves', '@OUTPUT@', '', '', '', '', '', '', '', '', '', '', '',
    # how many save files the machine holds, 2 or 1, for an export of one file (issue 716), or 3:
    # the two, the second failing part way, for an export that fails (issue 788)
    '{"settings": [{"name": "initFillByte", "display": "setting.initfillbyte", "description": "setting.initfillbyte.about", "type": "int", "min": 0, "max": 255, "default": 0}, {"name": "saveFiles", "display": "setting.initfillbyte", "description": "setting.initfillbyte.about", "type": "int", "min": 1, "max": 3, "default": 2}]}',
    '{"slots": [{"id": "rom", "title": "slot.rom", "min": 1, "max": 1, "formats": ["testrom"]}, {"id": "savedata", "title": "Save data", "min": 0, "max": 2, "formats": ["sav"]}, {"id": "savedgame", "title": "Saved game", "min": 0, "max": 1, "formats": ["dat", "zip"]}, {"id": "boardmemory", "title": "Board memory", "min": 0, "max": 1, "formats": ["nvmem"]}]}'],
  build_always_stale: true,
  build_by_default: false,
)
# the synthetic core linked low, at 0x10000000: a core whose memory must be at
# a fixed address (docs/fixed-addresses.md); x86-64 only, as such a core is
synth_low = custom_target(
  'synth-low',
  output: 'synth-low.chimeraCore',
  command: [find_program('python3'), files('viewmodel/tests/low-package.py'),
    repo_root / 'build/Cores/synth-box.chimeraCore', repo_root / 'tests/synth/package-box/synth-low.wbx', '@OUTPUT@'],
  build_always_stale: true,
  build_by_default: false,
)
if host_machine.cpu_family() == 'x86_64'
  # its memory held by something else: the open says what holds it, and
  # Chimera offers to start again with it kept (user-decided, 2026-12-08)
  test(
    'view models, held memory',
    test_vm,
    args: [synth_low, repo_root / 'tests/synth/roms/gridWalker.testrom'],
    env: ['ALSOFT_DRIVERS=null', 'CHIMERA_TEST_ONLY=heldMemory'],
    timeout: 120,
  )
endif
test(
  'view models',
  test_vm,
  args: [repo_root / 'build/Cores/synth-box.chimeraCore', repo_root / 'tests/synth/roms/gridWalker.testrom',
    repo_root / 'tests/synth/movies', repo_root / 'tests/synth/goldens', synth_again, synth_slots, synth_hashed, synth_game, synth_keys, synth_plain_game, synth_bios, synth_compile, synth_square, synth_48k, synth_wide, synth_shown, synth_kept, synth_unplugged, synth_nofile, synth_saves, synth_trouble],
  # OpenAL's device that plays to nowhere: the sound check runs with no speakers;
  # the ffmpeg the build ships, for the encode
  # and the headless runner, which compile sessions are
  env: ['ALSOFT_DRIVERS=null', 'CHIMERA_FFMPEG=' + (repo_root / 'build/dll/ffmpeg'),
    'CHIMERA_RUN=' + chimera_run.full_path()],
  # CI's slowest runners took most of three minutes for it, and macOS on
  # Intel more (2026-11-19: 166 s on Windows x64, past 180 s on macOS x86_64;
  # 2026-11-30, after issue 689's checks: 201 s on macOS x86_64, about 230 s
  # on the development machine). 600 leaves room (user-decided, 2026-11-30)
  timeout: 600,
)
# The seeks past the movie's end, as tests of their own beside it: each case
# starts machines of its own, and the view models' test was already most of
# its time limit on the slowest runners (2026-12-02)
foreach seek_case : [['seek past the end', 'seekPastEndStart'], ['seek past the end, new frames', 'seekPastEndRows']]
  test(
    seek_case[0],
    test_vm,
    args: [repo_root / 'build/Cores/synth-box.chimeraCore', repo_root / 'tests/synth/roms/gridWalker.testrom'],
    env: ['ALSOFT_DRIVERS=null', 'CHIMERA_TEST_ONLY=' + seek_case[1]],
    timeout: 300,
  )
endforeach

# a movie of 300,000 frames: what the window works out each frame does not
# grow with it (issues 734, 744); a test of its own, as the view models' test
# is most of its time limit already
test(
  'view models, long movie',
  test_vm,
  args: [repo_root / 'build/Cores/synth-box.chimeraCore', repo_root / 'tests/synth/roms/gridWalker.testrom'],
  env: ['ALSOFT_DRIVERS=null', 'CHIMERA_TEST_ONLY=longMovieCounters'],
  timeout: 300,
)

# a line of a long movie read, and a paste of many frames written, at a cost
# that does not grow with the movie: one write to the journal for a paste
# (2026-12-15); a test of its own, as the view models' test is most of its
# time limit already
test(
  'view models, movie reads and writes',
  test_vm,
  args: [repo_root / 'build/Cores/synth-box.chimeraCore', repo_root / 'tests/synth/roms/gridWalker.testrom'],
  env: ['ALSOFT_DRIVERS=null', 'CHIMERA_TEST_ONLY=movieReadsAndWrites'],
  timeout: 300,
)

# the copy kept against a crash, every so many seconds (0 none) and only what
# changed since the last, recovered after frames put on the end, after writes
# cut short and from a copy kept before (user-decided, 2026-12-07, issue 746);
# two windows on one project, each keeping its own folder, one running and one
# ended beside this one's; and a crash's work compared with the project whatever
# the file times say (user-decided, 2026-12-15); a test of its own, as the view
# models' test is most of its time limit already
test(
  'view models, crash copy',
  test_vm,
  args: [repo_root / 'build/Cores/synth-box.chimeraCore', repo_root / 'tests/synth/roms/gridWalker.testrom'],
  env: ['ALSOFT_DRIVERS=null', 'CHIMERA_TEST_ONLY=crashCopy'],
  timeout: 300,
)

# a branch loaded while the game plays: paused after, or playing on with
# TAStudio Settings' "Keep playing after loading a branch" (user-decided,
# 2026-12-09, issue 786); a test of its own, as the view models' test is most
# of its time limit already
test(
  'view models, branch keeps playing',
  test_vm,
  args: [repo_root / 'build/Cores/synth-box.chimeraCore', repo_root / 'tests/synth/roms/gridWalker.testrom'],
  env: ['ALSOFT_DRIVERS=null', 'CHIMERA_TEST_ONLY=branchKeepsPlaying'],
  timeout: 120,
)

# rewinding while the game plays: paused after, or playing on with
# TAStudio Settings' "Keep playing after rewinding" (user-decided,
# 2026-12-24, issue 868)
test(
  'view models, rewind keeps playing',
  test_vm,
  args: [repo_root / 'build/Cores/synth-box.chimeraCore', repo_root / 'tests/synth/roms/gridWalker.testrom'],
  env: ['ALSOFT_DRIVERS=null', 'CHIMERA_TEST_ONLY=rewindKeepsPlaying'],
  timeout: 120,
)

# the picture after a pause and after each Frame Advance is the frame's own,
# unthrottled and with Turbo held too (issue 794); a test of its own, as the
# view models' test is most of its time limit already
test(
  'view models, frame pictures',
  test_vm,
  args: [repo_root / 'build/Cores/synth-box.chimeraCore', repo_root / 'tests/synth/roms/gridWalker.testrom'],
  env: ['ALSOFT_DRIVERS=null', 'CHIMERA_TEST_ONLY=framePictures'],
  timeout: 120,
)

# TAStudio's State History Integrity Check compares the game's memory where
# two whole states differ: a good history passes, a RAM byte changed fails
# naming the domain and the byte, and states that differ only outside every
# memory domain pass with a note (user-decided, 2026-12-13); a test of its
# own, as the view models' test is most of its time limit already
test(
  'view models, state history check',
  test_vm,
  args: [repo_root / 'build/Cores/synth-box.chimeraCore', repo_root / 'tests/synth/roms/gridWalker.testrom'],
  env: ['ALSOFT_DRIVERS=null', 'CHIMERA_TEST_ONLY=historyCheckDomains'],
  timeout: 120,
)

# Encode Video's One file at the largest size: a picture that changes size
# gives several files without it and one with it, at the largest size, the
# smaller picture in the middle or stretched (user-decided, 2026-12-13, issue
# 815); a test of its own, as the view models' test is most of its time
# limit already
test(
  'view models, one file at the largest size',
  test_vm,
  args: [repo_root / 'build/Cores/synth-box.chimeraCore', repo_root / 'tests/synth/roms/gridWalker.testrom'],
  env: ['ALSOFT_DRIVERS=null', 'CHIMERA_TEST_ONLY=encodeLargest', 'CHIMERA_FFMPEG=' + (repo_root / 'build/dll/ffmpeg')],
  timeout: 300,
)

# Encode Video's lossless 16x preset, which Chimera encodes itself: the
# encoder alone, its frames read back by the ffmpeg the build ships and every
# pixel compared, and then a whole encode with the preset (a test of its own,
# as the view models' test is most of its time limit already)
test_h264_blocks = executable(
  'test-h264-blocks',
  'viewmodel/tests/test_h264_blocks.cpp',
  dependencies: [vm_dep],
  cpp_args: ['-UNDEBUG'],
  override_options: ['cpp_std=c++20'],
  build_by_default: true,
)
test('lossless 16x video', test_h264_blocks, env: ['CHIMERA_FFMPEG=' + (repo_root / 'build/dll/ffmpeg')], timeout: 120)
test(
  'view models, lossless 16x video',
  test_vm,
  args: [repo_root / 'build/Cores/synth-box.chimeraCore', repo_root / 'tests/synth/roms/gridWalker.testrom'],
  env: ['ALSOFT_DRIVERS=null', 'CHIMERA_TEST_ONLY=encodeLossless16x', 'CHIMERA_FFMPEG=' + (repo_root / 'build/dll/ffmpeg')],
  timeout: 120,
)

# Stop here in a long seek's dialog: each kind of long seek stopped part way,
# paused on the frame it reached with that frame's picture, the movie and the
# stored states as they were (user-decided, 2026-12-10, issue 802); a test of
# its own, as the view models' test is most of its time limit already
test(
  'view models, long seek stop here',
  test_vm,
  args: [repo_root / 'build/Cores/synth-box.chimeraCore', repo_root / 'tests/synth/roms/gridWalker.testrom'],
  env: ['ALSOFT_DRIVERS=null', 'CHIMERA_TEST_ONLY=longSeekStopHere'],
  timeout: 300,
)

# seeking far ahead after an un-applied edit must not see stale greenzone states
# past the edit and block silently without the long-seek dialog or seeking progress (issue 872)
test(
  'view models, seek feedback after edit',
  test_vm,
  args: [repo_root / 'build/Cores/synth-box.chimeraCore', repo_root / 'tests/synth/roms/gridWalker.testrom'],
  env: ['ALSOFT_DRIVERS=null', 'CHIMERA_TEST_ONLY=seekFeedbackAfterEdit'],
  timeout: 120,
)

# MCP tools for driving running Lua scripts: lua_input (keys + mouse while paused
# and while advancing frames) and run_lua(script=...) in a script's live state (issue 876)
test(
  'view models, mcp lua driving',
  test_vm,
  args: [repo_root / 'build/Cores/synth-box.chimeraCore', repo_root / 'tests/synth/roms/gridWalker.testrom'],
  env: ['ALSOFT_DRIVERS=null', 'CHIMERA_TEST_ONLY=mcpLuaDriving'],
  timeout: 120,
)

# the states a Turbo seek stores are the ones playing stores, and pass the
# state history check (2026-12-10); a test of its own, as the view models'
# test is most of its time limit already
test(
  'view models, turbo seek states',
  test_vm,
  args: [repo_root / 'build/Cores/synth-box.chimeraCore', repo_root / 'tests/synth/roms/gridWalker.testrom'],
  env: ['ALSOFT_DRIVERS=null', 'CHIMERA_TEST_ONLY=turboSeekStoredStates'],
  timeout: 120,
)

# the picture on its way to the window, at 1080p: handed over and taken with
# no lock held over the pixels, and what each costs printed (issues 771, 776)
test(
  'view models, picture handover',
  test_vm,
  args: [repo_root / 'build/Cores/synth-box.chimeraCore', repo_root / 'tests/synth/roms/gridWalker.testrom'],
  env: ['CHIMERA_TEST_ONLY=pictureHandover'],
  timeout: 60,
)

# a firmware that takes any file of its size: New Project, the Firmware
# window and an open that locates the file (user-decided, 2026-12-04); a test
# of its own, as the view models' test is most of its time limit already
test(
  'view models, firmware of any dump',
  test_vm,
  args: [repo_root / 'build/Cores/synth-box.chimeraCore', repo_root / 'tests/synth/roms/gridWalker.testrom', synth_any, synth_hashed],
  env: ['ALSOFT_DRIVERS=null', 'CHIMERA_TEST_ONLY=anyFirmware'],
  timeout: 300,
)

# new settings with which the core never comes back: the start given up after
# eight seconds (two minutes by default), then the ones it had
test(
  'view models, settings that hang',
  test_vm,
  args: [repo_root / 'build/Cores/synth-box.chimeraCore', repo_root / 'tests/synth/roms/gridWalker.testrom',
    repo_root / 'tests/synth/movies', repo_root / 'tests/synth/goldens', synth_again, synth_slots, synth_hashed, synth_game, synth_keys, synth_plain_game, synth_bios, synth_compile, synth_square, synth_48k, synth_wide, synth_shown, synth_kept, synth_unplugged, synth_nofile, synth_saves, synth_trouble],
  env: ['ALSOFT_DRIVERS=null', 'CHIMERA_TEST_ONLY=settingsThatHang', 'CHIMERA_START_TIMEOUT_MS=8000'],
  timeout: 300,
)

# calls of the MCP server nobody waits for any more (issue 808): the window's
# picture never drawn, with the real chimera-mcp cancelling a call, ended
# while one is held, and its input closed while one is held; not on Windows,
# as the window's other MCP tests
if host_machine.system() != 'windows'
  test(
    'view models, mcp calls let go',
    test_vm,
    args: [repo_root / 'build/Cores/synth-box.chimeraCore', repo_root / 'tests/synth/roms/gridWalker.testrom'],
    env: ['ALSOFT_DRIVERS=null', 'CHIMERA_TEST_ONLY=mcpLetGo', 'CHIMERA_MCP=' + (meson.project_build_root() / 'chimera-mcp'),
      'CHIMERA_MCP_NAME=vmtest808'],
    is_parallel: false,
    timeout: 120,
  )
endif

qt6 = import('qt6')
# macOS: Qt is a set of frameworks, and the private headers (main.cpp asks for
# the graphics card's) are in the framework's folder for the version, which
# the dependency does not add
qt_private_args = []
qt_gui_pc = disabler()
if host_machine.system() == 'darwin'
  qt_gui_pc = dependency('qt6', modules: ['Gui'], required: get_option('qt_ui'))
endif
if host_machine.system() == 'darwin' and qt_gui_pc.found()
  qt_private_args = ['-I' + qt_gui_pc.get_variable(pkgconfig: 'libdir') / 'QtGui.framework/Headers' / qt_gui_pc.version() / 'QtGui']
endif
qt_dep = dependency('qt6', modules: ['Core', 'Gui', 'Qml', 'Quick', 'QuickControls2'], required: get_option('qt_ui'))
# A core's own windows reach nothing (issue 610). A Qt built without its
# network module (Chimera's own, for the Linux and Windows releases) gives
# QML no way to reach anything; a Qt with it (Qt's download: development,
# the tests, macOS) has a core window's QML engine send every request to a
# manager that refuses it, Chimera's one network class (qt/core_windows.cpp,
# which will not build with such a Qt and without this; tools/check-no-network.sh)
qt_network_dep = dependency('qt6', modules: ['Network'], required: false) # refuses, never sends
qt_refusing = declare_dependency()
if qt_network_dep.found()
  qt_refusing = declare_dependency(dependencies: [qt_network_dep], compile_args: ['-DCHIMERA_QML_REFUSER=1'])
endif
if qt_dep.found()
  qt_dep = declare_dependency(dependencies: [qt_dep, qt_refusing])
endif
if host_machine.system() == 'darwin' and qt_dep.found() and qt_gui_pc.found()
  # the frameworks are found where Qt is (a bundle carries its own: macdeployqt)
  qt_dep = declare_dependency(dependencies: [qt_dep],
    link_args: ['-Wl,-rpath,' + qt_gui_pc.get_variable(pkgconfig: 'libdir')])
endif
if qt_dep.found()
  qt_moc = qt6.compile_moc(
    headers: ['qt/qml_view_model.hpp', 'qt/picture_item.hpp', 'qt/piano_roll_item.hpp', 'qt/key_names.hpp', 'qt/menu_letters.hpp', 'qt/theme_palette.hpp', 'qt/clipboard_relay.hpp', 'qt/picture_files.hpp', 'qt/pointer_capture.hpp', 'qt/button_router.hpp', 'qt/headless_run.hpp', 'qt/portal_file_chooser.hpp', 'qt/file_places.hpp', 'qt/system_file_dialog.hpp', 'qt/core_windows.hpp', 'qt/window_placer.hpp'],
    include_directories: [vm_inc, engine_inc],
    dependencies: [qt_dep],
  )
  # the resource compiler runs on the build machine; its Qt may pack with
  # zstd, which a Qt built without zstd (the Windows one) cannot unpack
  qt_rcc = qt6.compile_resources(sources: ['qt/ui.qrc'], extra_args: ['--no-zstd'])
  qt_dialogs_rcc = qt6.compile_resources(name: 'dialogs', sources: ['qt/dialogs.qrc'], extra_args: ['--no-zstd'])
  # Chimera's icon on the program and its windows on Windows, and what the
  # program's file says it is (name, version with the commit, licence),
  # the version read again at every build
  qt_icon = []
  if host_machine.system() == 'windows'
    rc_version_h = vcs_tag(
      command: ['git', '-C', repo_root, 'log', '-1', '--abbrev=8', '--format=' + meson.project_version() + ' (%h)'],
      input: 'qt/rc_version.h.in',
      output: 'rc_version.h',
      replace_string: '@VERSION@',
      fallback: meson.project_version(),
    )
    version_numbers = meson.project_version().split('.') + ['0', '0', '0']
    qt_icon = import('windows').compile_resources('qt/chimera.rc',
      depend_files: 'qt/chimera.manifest',
      depends: rc_version_h,
      include_directories: include_directories('.'),
      args: ['-DCHIMERA_VERSION_NUMBERS=' + ','.join(version_numbers[0], version_numbers[1], version_numbers[2], version_numbers[3])])
  endif
  qt_sources = [
    'qt/main.cpp',
    'qt/headless_run.cpp',
    'qt/qml_view_model.cpp',
    'qt/picture_item.cpp',
    'qt/piano_roll_item.cpp',
    'qt/key_names.cpp',
    'qt/key_filter.cpp',
    'qt/menu_letters.cpp',
    'qt/popup_graphics.cpp',
    'qt/shortcut_owners.cpp',
    'qt/single_instance.cpp',
    'qt/theme_palette.cpp',
    'qt/translations.cpp',
    'qt/pointer_capture.cpp',
    'qt/overlay_painter.cpp',
    'qt/jump_list.cpp',
    'qt/portal_file_chooser.cpp',
    'qt/file_places.cpp',
    'qt/system_file_dialog.cpp',
    'qt/win32_file_dialog.cpp',
    'qt/project_windows.cpp',
    'qt/core_windows.cpp',
    'qt/window_placer.cpp',
    qt_moc,
    qt_rcc,
    qt_dialogs_rcc,
  ]
  if host_machine.system() == 'darwin'
    # the Window menu's Move & Resize keys for every window, AppKit's (qt/mac_window_menu.hpp)
    add_languages('objcpp', native: false)
    qt_sources += ['qt/mac_window_menu.mm']
  endif
  if host_machine.system() == 'windows'
    # the window is a DLL in lib\ with everything it needs, and chimera.exe
    # a launcher that loads it from there (qt/launcher.c); qt.conf, built in,
    # sends Qt to lib\ for its plugins and QML
    qt_conf = qt6.compile_resources(name: 'windows_conf', sources: ['qt/windows.qrc'], extra_args: ['--no-zstd'])
    shared_library(
      'chimera-qt-app',
      qt_sources + [qt_conf],
      name_prefix: '',
      # Gui's private headers for its Windows window's interface (the border in full screen)
      dependencies: [vm_dep, qt_dep, dependency('qt6', modules: ['Core', 'Gui'], private_headers: true)],
      # the view models have a Signal::emit; Qt's "emit" keyword would eat it
      cpp_args: ['-DQT_NO_KEYWORDS', '-DCHIMERA_QT_LIBRARY'],
      # the jump list's COM and shell calls
      link_args: ['-lole32', '-lshell32', '-lshlwapi', '-luuid', '-lpropsys'],
      override_options: ['cpp_std=c++20'],
      install: true,
      install_dir: 'dll',
    )
    chimera_qt = executable(
      'chimera',
      ['qt/launcher.c', qt_icon],
      # a release opens no console window beside the window; a debug build
      # keeps one for what the window writes
      win_subsystem: get_option('debug') ? 'console' : 'windows',
      install: true,
      install_dir: 'dll',
    )
  else
    chimera_qt = executable(
      'chimera',
      qt_sources,
      # libdbus is loaded when the desktop's file chooser is asked for (portal_file_chooser.cpp);
      # Qt's private headers for the graphics card the window draws on (main.cpp)
      dependencies: [vm_dep, qt_dep, dl_dep, dependency('qt6', modules: ['Core', 'Gui'], private_headers: true)],
      # the view models have a Signal::emit; Qt's "emit" keyword would eat it
      cpp_args: ['-DQT_NO_KEYWORDS'] + qt_private_args,
      objcpp_args: ['-std=c++20'],
      link_args: host_machine.system() == 'darwin' ? ['-framework', 'AppKit'] : [],
      override_options: ['cpp_std=c++20'],
      install: true,
      install_dir: 'dll',
    )
  endif
  # the window's tests play a game in a project of its own, as a game runs
  # only in a project (owner, 2026-10-26)
  window_game = custom_target(
    'window-game',
    output: ['gridWalker.chimeraProject', 'gridWalker.testrom'],
    command: [find_program('python3'), files('qt/tests/game-project.py'), repo_root / 'build/Cores/synth-box.chimeraCore',
      repo_root / 'tests/synth/roms/gridWalker.testrom', '@OUTPUT0@'],
    build_by_default: false,
  )
  # the whole window loads (every QML file, every view model bound), runs a
  # game for a second and quits cleanly: a QML mistake fails here, not at
  # someone's desk
  window_run = files('qt/tests/window-run.py')
  test(
    'window loads',
    find_program('python3'),
    args: [window_run, meson.current_build_dir() / 'window-test', '50', chimera_qt, window_game[0],
      repo_root / 'build/Cores/synth-box.chimeraCore', '--play', '--measure', '1', '--show', 'lua'],
    env: ['CHIMERA_QT_STRICT_QML=1'],
    timeout: 60,
  )
  # client.getconfig's names and client.gettool's tools, where every view
  # model is: a name tied to a setting the window lacks reads nil and fails
  test(
    'lua config names',
    find_program('python3'),
    args: [window_run, meson.current_build_dir() / 'lua-config-test', '50', chimera_qt, window_game[0],
      repo_root / 'build/Cores/synth-box.chimeraCore', '--play', '--lua', files('qt/tests/lua-config-names.lua')],
    timeout: 60,
  )
  # a script's questions about TAStudio's cells reach the rolls the window
  # draws, which TAStudio's window makes after the program has started
  test(
    'tastudio queries',
    find_program('python3'),
    args: [window_run, meson.current_build_dir() / 'tastudio-queries-test', '50', chimera_qt, window_game[0],
      repo_root / 'build/Cores/synth-box.chimeraCore', '--play', '--lua', files('qt/tests/tastudio-queries.lua')],
    timeout: 60,
  )
  # the on-screen text's size while it does not grow with the window (issue 488)
  test(
    'osd text size',
    find_program('python3'),
    args: [files('qt/tests/osd-text-size.py'), chimera_qt, meson.current_build_dir() / 'osd-text-size-test', window_game[0],
      repo_root / 'build/Cores/synth-box.chimeraCore', files('qt/tests/osd-text-size.lua')],
    env: ['CHIMERA_QT_STRICT_QML=1'],
    timeout: 300,
  )
  # the input display is drawn in Previous Frame Input's colour while
  # TAStudio records, and in Movie Input's otherwise
  test(
    'osd input colour',
    find_program('python3'),
    args: [files('qt/tests/osd-input-colour.py'), chimera_qt, meson.current_build_dir() / 'osd-input-colour-test', window_game[0],
      repo_root / 'build/Cores/synth-box.chimeraCore'],
    env: ['CHIMERA_QT_STRICT_QML=1'],
    timeout: 300,
  )
  # a theme file that still gives the roles taken out of the themes on
  # 2026-12-15 loads, and those roles change no window's picture
  test(
    'theme old roles',
    find_program('python3'),
    args: [files('qt/tests/theme-old-roles.py'), chimera_qt, meson.current_build_dir() / 'theme-old-roles-test', window_game[0],
      repo_root / 'build/Cores/synth-box.chimeraCore', meson.current_source_dir() / 'qt/themes/dark.json'],
    env: ['CHIMERA_QT_STRICT_QML=1'],
    timeout: 300,
  )
  # a branch loaded from a reopened project shows its picture at the size the
  # machine's frames are, and the window keeps the size Window Size gives it (issue 688)
  test(
    'branch window size',
    find_program('python3'),
    args: [files('qt/tests/branch-window-size.py'), meson.current_build_dir() / 'branch-window-size-test', chimera_qt, window_game[0],
      repo_root / 'build/Cores/synth-box.chimeraCore', files('qt/tests/branch-window-size.lua')],
    env: ['CHIMERA_QT_STRICT_QML=1'],
    timeout: 150,
  )
  # a branch's screenshot has what the window draws over the picture (the
  # counters, a script's text) with TAStudio Settings' option on, and is the
  # game's picture alone with it off, as at first (issue 766)
  test(
    'branch osd',
    find_program('python3'),
    args: [files('qt/tests/branch-osd.py'), chimera_qt, meson.current_build_dir() / 'branch-osd-test', window_game[0],
      repo_root / 'build/Cores/synth-box.chimeraCore', files('qt/tests/branch-osd.lua')],
    env: ['CHIMERA_QT_STRICT_QML=1'],
    timeout: 300,
  )
  # TAStudio's branch list as branches are made and updated: no row asks
  # the piano roll anything with nothing for a frame (issue 483); strict,
  # any call of the window's given the wrong arguments fails the run
  test(
    'tastudio branches',
    find_program('python3'),
    args: [window_run, meson.current_build_dir() / 'tastudio-branches-test', '90', chimera_qt, window_game[0],
      repo_root / 'build/Cores/synth-box.chimeraCore', '--play', '--lua', files('qt/tests/tastudio-branches.lua')],
    env: ['CHIMERA_QT_STRICT_QML=1'],
    timeout: 120,
  )
  # Chimera's command line, as the window that replaces it takes it
  test(
    'command line',
    find_program('python3'),
    args: [files('qt/tests/command-line.py'), chimera_qt, meson.current_build_dir() / 'command-line-test', window_game[0],
      repo_root / 'build/Cores/synth-box.chimeraCore'],
    timeout: 300,
  )
  # Chimera's --headless, for runs nobody watches (the cores' tests): no
  # display, and what would wait for a person ends the run, said
  test(
    'headless',
    find_program('python3'),
    args: [files('qt/tests/headless.py'), chimera_qt, meson.current_build_dir() / 'headless-test',
      repo_root / 'build/Cores/synth-box.chimeraCore', repo_root / 'tests/synth/roms/gridWalker.testrom'],
    timeout: 300,
  )
  # a restart with changes not saved asks first, as closing does; a script's
  # reboot is not asked about (user-decided, 2026-12-02)
  # a core's memory held: chimera-run says what holds it, starts again
  # keeping it and runs as without; the window asks to start again
  # (docs/fixed-addresses.md, user-decided 2026-12-08)
  if host_machine.cpu_family() == 'x86_64' and host_machine.system() == 'linux'
    test(
      'kept memory',
      find_program('python3'),
      args: [files('qt/tests/kept-memory.py'), chimera_run.full_path(), chimera_qt, meson.current_build_dir() / 'kept-memory-test',
        synth_low, repo_root / 'tests/synth/roms/gridWalker.testrom', repo_root / 'tests/synth/movies/gridWalker.win.txt',
        meson.current_source_dir() / 'qt'],
      timeout: 300,
    )
  endif
  test(
    'restart question',
    find_program('python3'),
    args: [files('qt/tests/restart-question.py'), chimera_qt, meson.current_build_dir() / 'restart-question-test',
      repo_root / 'build/Cores/synth-box.chimeraCore', repo_root / 'tests/synth/roms/gridWalker.testrom',
      meson.current_source_dir() / 'qt'],
    timeout: 300,
  )
  # quitting asks what closing RAM Watch, the Lua Console and Macro Input
  # asks, after the project's question; Customize's box skips them all
  # (user-decided, 2026-12-15)
  test(
    'quit questions headless',
    find_program('python3'),
    args: [files('qt/tests/quit-questions.py'), chimera_qt, meson.current_build_dir() / 'quit-questions-headless-test',
      repo_root / 'build/Cores/synth-box.chimeraCore', repo_root / 'tests/synth/roms/gridWalker.testrom',
      meson.current_source_dir() / 'qt'],
    timeout: 300,
  )
  # New Project's window waits for the project it makes, and says why one
  # is refused (issue 422); no page waits on a change Qt never sends
  test(
    'new project window',
    find_program('python3'),
    args: [files('qt/tests/new-project-window.py'), chimera_qt, meson.current_build_dir() / 'new-project-window-test',
      repo_root / 'build/Cores/synth-box.chimeraCore', repo_root / 'tests/synth/roms/gridWalker.testrom',
      meson.current_source_dir() / 'qt'],
    timeout: 300,
  )
  # what the window draws, seen in its pictures: Capture OSD writes the
  # picture area's size, a script's text breaks at new lines, and the Lua
  # Console's list has its grid
  test(
    'window drawing',
    find_program('python3'),
    args: [files('qt/tests/window-drawing.py'), chimera_qt, meson.current_build_dir() / 'window-drawing-test', window_game[0],
      repo_root / 'build/Cores/synth-box.chimeraCore', files('qt/tests/window-drawing.lua')],
    timeout: 300,
  )
  # a theme reaches Qt Quick's controls, which take the platform's colours
  # and not the application's unless each window is given the theme
  test_theme = executable(
    'test-theme',
    ['qt/tests/test_theme.cpp', 'qt/theme_palette.cpp', 'qt/portal_file_chooser.cpp', 'qt/file_places.cpp',
      qt6.compile_moc(headers: ['qt/theme_palette.hpp', 'qt/portal_file_chooser.hpp', 'qt/file_places.hpp'], dependencies: [qt_dep]), qt_dialogs_rcc],
    dependencies: [qt_dep, dl_dep],
    override_options: ['cpp_std=c++20'],
  )
  test('theme', test_theme, args: [meson.current_source_dir() / 'qt'], env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'CHIMERA_FILE_CHOOSER=builtin'], timeout: 60)
  # the file and folder dialogs on Linux: the desktop's chooser through its
  # portal (a stand-in one on a bus of the test's own), and Chimera's own
  # where there is none (docs/file-picker.md)
  if host_machine.system() != 'windows'
    # (macOS has the system's own, through Qt, as Windows does: this chooser is Linux's)
    if host_machine.system() == 'linux'
      test_file_chooser = executable(
        'test-file-chooser',
        ['qt/tests/test_file_chooser.cpp', 'qt/portal_file_chooser.cpp', 'qt/file_places.cpp',
          qt6.compile_moc(headers: ['qt/portal_file_chooser.hpp', 'qt/file_places.hpp'], dependencies: [qt_dep]), qt_dialogs_rcc],
        dependencies: [qt_dep, dl_dep],
        override_options: ['cpp_std=c++20'],
      )
      test('file chooser', find_program('python3'), args: [files('qt/tests/file-chooser.py'), test_file_chooser], timeout: 180)
    endif
    # a gamepad input bound to a hotkey runs it as a key does (issue 466): a
    # stand-in SDL3's pad presses Pause, and a project opened paused runs
    stand_in_sdl = shared_library('stand-in-sdl', 'qt/tests/stand_in_sdl.c', build_by_default: false)
    test(
      'gamepad hotkeys',
      find_program('python3'),
      args: [files('qt/tests/gamepad-hotkeys.py'), chimera_qt, meson.current_build_dir() / 'gamepad-hotkeys-test', window_game[0],
        repo_root / 'build/Cores/synth-box.chimeraCore', stand_in_sdl, files('qt/tests/gamepad-hotkeys.lua')],
      timeout: 120,
    )
  endif
  # the window's texts come from the engine's language tables, in the
  # language the person's system or choice gives (docs/translations.md)
  test_translations = executable(
    'test-translations',
    ['qt/tests/test_translations.cpp', 'qt/translations.cpp'],
    include_directories: [engine_inc],
    link_with: [chimera_shared],
    dependencies: [qt_dep],
    override_options: ['cpp_std=c++20'],
  )
  test('translations', test_translations, env: ['QT_QPA_PLATFORM=offscreen'], timeout: 30)
  # keys are named by their place, as Chimera's, whatever the layout, with
  # the modifier keys merged or each side its own
  test_key_names = executable(
    'test-key-names',
    ['qt/tests/test_key_names.cpp', 'qt/key_names.cpp', qt6.compile_moc(headers: ['qt/key_names.hpp'], dependencies: [qt_dep])],
    dependencies: [qt_dep, vm_dep],
    override_options: ['cpp_std=c++20'],
  )
  test('key names', test_key_names, env: ['QT_QPA_PLATFORM=offscreen'], timeout: 60)
  # a key a hotkey takes is not a menu's, and the menus' letters are drawn
  # while the keyboard works them (issue 405); Qt's test module drives the
  # keys, and the Windows Qt is built without it
  qt_test_dep = dependency('qt6', modules: ['Core', 'Gui', 'Qml', 'Quick', 'QuickControls2', 'Test'], required: false)
if host_machine.system() == 'darwin' and qt_test_dep.found() and qt_gui_pc.found()
  qt_test_dep = declare_dependency(dependencies: [qt_test_dep],
    link_args: ['-Wl,-rpath,' + qt_gui_pc.get_variable(pkgconfig: 'libdir')])
endif
  if qt_test_dep.found()
    test_key_filter = executable(
      'test-key-filter',
      ['qt/tests/test_key_filter.cpp', 'qt/key_filter.cpp', 'qt/key_names.cpp', 'qt/menu_letters.cpp',
        qt6.compile_moc(headers: ['qt/key_names.hpp', 'qt/menu_letters.hpp'], dependencies: [qt_dep]), qt_rcc],
      dependencies: [qt_test_dep, vm_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('key filter', test_key_filter, env: ['QT_QPA_PLATFORM=offscreen', 'ALSOFT_DRIVERS=null'], timeout: 60)
    # the pointer over the picture: a button let go is told where the
    # pointer was, not at the corner Qt's emptied point says (issue 424)
    test_picture_pointer = executable(
      'test-picture-pointer',
      ['qt/tests/test_picture_pointer.cpp', qt_rcc],
      dependencies: [qt_test_dep],
      override_options: ['cpp_std=c++20'],
    )
    test('picture pointer', test_picture_pointer, env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software'], timeout: 60)
    # integer scale gives every game pixel the same whole number of the
    # screen's pixels, on a screen scaled to 125% or 150% too
    test_picture_scale = executable(
      'test-picture-scale',
      ['qt/tests/test_picture_scale.cpp', 'qt/picture_item.cpp', 'qt/qml_view_model.cpp',
        qt6.compile_moc(headers: ['qt/picture_item.hpp', 'qt/qml_view_model.hpp'], dependencies: [qt_dep])],
      dependencies: [qt_test_dep, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('picture scale', test_picture_scale, env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software'], timeout: 60)
    test('picture scale 125', test_picture_scale,
      env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'QT_SCALE_FACTOR=1.25'], timeout: 60)
    test('picture scale 150', test_picture_scale,
      env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'QT_SCALE_FACTOR=1.5'], timeout: 60)
    # Capture Mouse: the movement goes on past the picture's edges (issue 703); and at a 1.5 scale
    test_pointer_capture = executable(
      'test-pointer-capture',
      ['qt/tests/test_pointer_capture.cpp', 'qt/pointer_capture.cpp',
        qt6.compile_moc(headers: ['qt/pointer_capture.hpp'], dependencies: [qt_dep])],
      dependencies: [qt_test_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('pointer capture', test_pointer_capture, env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software'], timeout: 60)
    test('pointer capture scaled', test_pointer_capture,
      env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'QT_SCALE_FACTOR=1.5'], timeout: 60)
    # TAStudio's text prompt: the field fits, Enter is OK (issues 437, 455)
    test_text_prompt = executable(
      'test-text-prompt',
      ['qt/tests/test_text_prompt.cpp', qt_rcc],
      dependencies: [qt_test_dep],
      override_options: ['cpp_std=c++20'],
    )
    test('text prompt', test_text_prompt, env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'QT_QUICK_CONTROLS_STYLE=Basic'], timeout: 60)
    # the Reproducible Media Maker after a folder is packed: no text over
    # other text or the buttons, long text and large fonts too (issue 619)
    test_media_maker = executable(
      'test-media-maker',
      ['qt/tests/test_media_maker.cpp', qt_rcc, qt_dialogs_rcc],
      dependencies: [qt_test_dep],
      override_options: ['cpp_std=c++20'],
    )
    test('media maker', test_media_maker, env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'QT_QUICK_CONTROLS_STYLE=Basic', 'CHIMERA_FILE_CHOOSER=builtin'], timeout: 60)
    # Encode Video's One file at the largest size: the box sets it and offers
    # Pad, and is greyed with a note while a size is set (issue 815)
    test_encode_window = executable(
      'test-encode-window',
      ['qt/tests/test_encode_window.cpp', qt_rcc, qt_dialogs_rcc],
      dependencies: [qt_test_dep],
      override_options: ['cpp_std=c++20'],
    )
    test('encode video window', test_encode_window, env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'QT_QUICK_CONTROLS_STYLE=Basic', 'CHIMERA_FILE_CHOOSER=builtin'], timeout: 60)
    # a long seek's dialogs: the question answered by Yes, No or Escape, the
    # progress shown and cancelled by Cancel or Escape (issue 595)
    test_long_seek = executable(
      'test-long-seek',
      ['qt/tests/test_long_seek.cpp', qt_rcc],
      dependencies: [qt_test_dep],
      override_options: ['cpp_std=c++20'],
    )
    test('long seek', test_long_seek, env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'QT_QUICK_CONTROLS_STYLE=Basic'], timeout: 60)
    # a dialog that says one thing is as wide as its message up to a limit,
    # where the message wraps, in the middle of its window, however wide the
    # window: measured over a window 1600 pixels wide (issue 764)
    test_message_boxes = executable(
      'test-message-boxes',
      ['qt/tests/test_message_boxes.cpp', 'qt/translations.cpp', qt_rcc, qt_dialogs_rcc],
      include_directories: [engine_inc],
      link_with: [chimera_shared],
      dependencies: [qt_test_dep],
      override_options: ['cpp_std=c++20'],
    )
    test('message box sizes', test_message_boxes, env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software'], timeout: 60)
    # every dialog that says one thing is a MessageBox, read from the QML (issue 764)
    test('message boxes', find_program('python3'), args: [files('qt/tests/message-boxes.py'), meson.current_source_dir() / 'qt'])
    if host_machine.system() == 'darwin'
      # the Window menu's Move & Resize keys in every window's menu bar: the
      # windows menu follows the menu bar shown (qt/mac_window_menu.hpp)
      test_mac_windows_menu = executable(
        'test-mac-windows-menu',
        ['qt/tests/test_mac_windows_menu.mm', 'qt/mac_window_menu.mm'],
        objcpp_args: ['-std=c++20'],
        link_args: ['-framework', 'AppKit'],
      )
      test('mac windows menu', test_mac_windows_menu, timeout: 30)
    endif
    # every modal window is a sheet on a Mac, not over other apps (issue 541)
    test('mac sheets', find_program('python3'), args: [files('qt/tests/mac-sheets.py'), meson.current_source_dir() / 'qt'])
    # every colour role a theme gives paints something: the window's code asks
    # for each by name, and the shipped themes give no other. It reads the
    # repository's own files, the whole source folder and the themes, so a
    # build for another system does not carry it: that build's tests are
    # packed with the files they name (tools/export-tests.py) and run on a
    # machine that has no repository
    if not cross_build_for_other_os
      test('theme roles', find_program('python3'), args: [files('qt/tests/theme-roles.py'), repo_root])
    endif
    # TAStudio's Branches and Markers panels each have a Delete button for
    # the rows picked in their list (issue 692)
    test('tastudio list buttons', find_program('python3'), args: [files('qt/tests/tastudio-list-buttons.py'), meson.current_source_dir() / 'qt'])
    # TAStudio's menu rows that ask for a number or text open dialogs made
    # from FieldDialog, and no dialog with a field is a plain one (issue 747)
    test('tastudio menu prompts', find_program('python3'), args: [files('qt/tests/tastudio-menu-prompts.py'), meson.current_source_dir() / 'qt'])
    # every list's rows end where its scroll bar begins, read from the QML (issue 724)
    test('list rows qml', find_program('python3'), args: [files('qt/tests/list-rows.py'), meson.current_source_dir() / 'qt'])
    # no two items of one menu share a shortcut letter, in any language (2026-12-15)
    test('menu letters', find_program('python3'),
      args: [files('qt/tests/menu-letters.py'), meson.current_source_dir() / 'qt', meson.project_source_root() / 'languages'])
    # a button clicked ends the editing of a box: a number typed is its value
    # when OK reads it, on a Mac too (issue 540)
    test_button_focus = executable(
      'test-button-focus',
      ['qt/tests/test_button_focus.cpp', qt_rcc],
      dependencies: [qt_test_dep],
      override_options: ['cpp_std=c++20'],
    )
    test('button focus', test_button_focus, env: ['QT_QPA_PLATFORM=offscreen'], timeout: 60)
    # the box a key is bound in takes every key, a window's shortcut on it
    # notwithstanding: Escape empties it again (issue 431)
    test_binding_box = executable(
      'test-binding-box',
      ['qt/tests/test_binding_box.cpp', 'qt/key_names.cpp',
        qt6.compile_moc(headers: ['qt/key_names.hpp'], dependencies: [qt_dep]), qt_rcc],
      dependencies: [qt_test_dep, vm_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('binding box', test_binding_box, env: ['QT_QPA_PLATFORM=offscreen'], timeout: 60)
    # TAStudio's Branches and Markers lists pick many rows with Ctrl and
    # Shift, to remove them at once (issue 494)
    test_roll_table = executable(
      'test-roll-table',
      ['qt/tests/test_roll_table.cpp', qt_rcc],
      dependencies: [qt_test_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('roll table', test_roll_table, env: ['QT_QPA_PLATFORM=offscreen'], timeout: 60)
    # RAM Search's and RAM Watch's rows picked by a drag, the list scrolling
    # under it when held past the bottom (issue 554)
    test_list_mouse = executable(
      'test-list-mouse',
      ['qt/tests/test_list_mouse.cpp', qt_rcc],
      dependencies: [qt_test_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('list mouse', test_list_mouse, env: ['QT_QPA_PLATFORM=offscreen'], timeout: 60)
    # the clipboard on a busy system: set once, read back, set again until it
    # takes, said when it never does (issue 485)
    test_clipboard_relay = executable(
      'test-clipboard-relay',
      ['qt/tests/test_clipboard_relay.cpp', qt6.compile_moc(headers: ['qt/clipboard_relay.hpp'], dependencies: [qt_dep])],
      dependencies: [qt_test_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('clipboard relay', test_clipboard_relay, env: ['QT_QPA_PLATFORM=offscreen'], timeout: 60)
    # the menus: as wide as their widest row, below the menu bar, closed
    # when their window loses the keyboard (issues 449, 450, 452, 463); the
    # menu bar's text whole after full screen (issue 451)
    test_menus = executable(
      'test-menus',
      ['qt/tests/test_menus.cpp', 'qt/menu_letters.cpp',
        qt6.compile_moc(headers: ['qt/menu_letters.hpp'], dependencies: [qt_dep]), qt_rcc],
      dependencies: [qt_test_dep],
      override_options: ['cpp_std=c++20'],
    )
    test('menus', test_menus, env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software'], timeout: 60)
    # a menu's rows keep their text after Alt has come and gone, as Alt-Tab
    # presses it, and the letter is underlined only while Alt is held (issue 471)
    test_menu_text = executable(
      'test-menu-text',
      ['qt/tests/test_menu_text.cpp', 'qt/menu_letters.cpp',
        qt6.compile_moc(headers: ['qt/menu_letters.hpp'], dependencies: [qt_dep]), qt_rcc],
      dependencies: [qt_test_dep],
      override_options: ['cpp_std=c++20'],
    )
    test('menu text', test_menu_text, env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software'], timeout: 60)
    # the rows of a tool window's menus start their text in one column, a
    # submenu's row (Recent) and a row with a picture too (issue 741)
    test_menu_rows = executable(
      'test-menu-rows',
      ['qt/tests/test_menu_rows.cpp', 'qt/qml_view_model.cpp', 'qt/menu_letters.cpp',
        qt6.compile_moc(headers: ['qt/qml_view_model.hpp', 'qt/menu_letters.hpp'], dependencies: [qt_dep]), qt_rcc, qt_dialogs_rcc],
      dependencies: [qt_test_dep, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('menu rows', test_menu_rows,
      env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'CHIMERA_FILE_CHOOSER=builtin', 'ALSOFT_DRIVERS=null'], timeout: 60)
    # a menu's choice clicked while ticked stays ticked: Speed/Skip's speeds
    # (issue 767), Turbo/Unthrottled Draws and the tool windows' choices,
    # over the program's view models; no choice row in the window's QML
    # written so that a click unticks it
    test_menu_choices = executable(
      'test-menu-choices',
      ['qt/tests/test_menu_choices.cpp', 'qt/qml_view_model.cpp', 'qt/menu_letters.cpp',
        qt6.compile_moc(headers: ['qt/qml_view_model.hpp', 'qt/menu_letters.hpp'], dependencies: [qt_dep]), qt_rcc, qt_dialogs_rcc],
      dependencies: [qt_test_dep, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('menu choices', test_menu_choices, args: [meson.current_source_dir() / 'qt'],
      env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'CHIMERA_FILE_CHOOSER=builtin', 'ALSOFT_DRIVERS=null'], timeout: 60)
    # tool windows keep room for what they hold: RAM Search's side whole at the
    # window's least size (issue 742), the Cache Manager's list as wide as its
    # columns and left where it was scrolled to (issue 743)
    test_window_room = executable(
      'test-window-room',
      ['qt/tests/test_window_room.cpp', 'qt/qml_view_model.cpp', 'qt/portal_file_chooser.cpp', 'qt/file_places.cpp',
        qt6.compile_moc(headers: ['qt/qml_view_model.hpp', 'qt/portal_file_chooser.hpp', 'qt/file_places.hpp'], dependencies: [qt_dep]),
        qt_rcc, qt_dialogs_rcc],
      dependencies: [qt_test_dep, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('window room', test_window_room, args: [meson.current_build_dir() / 'window-room-test'],
      env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'CHIMERA_FILE_CHOOSER=builtin', 'ALSOFT_DRIVERS=null'], timeout: 60)
    # texts measured in every language: Configure Hotkeys' names whole, with a
    # gap before their boxes, and three whole columns as it opens (issue 825),
    # and Special Commands' texts and OK whole inside its window (issue 827)
    test_window_texts = executable(
      'test-window-texts',
      ['qt/tests/test_window_texts.cpp', 'qt/qml_view_model.cpp', 'qt/portal_file_chooser.cpp', 'qt/file_places.cpp',
        'qt/key_names.cpp', 'qt/translations.cpp',
        qt6.compile_moc(headers: ['qt/qml_view_model.hpp', 'qt/portal_file_chooser.hpp', 'qt/file_places.hpp', 'qt/key_names.hpp'],
          dependencies: [qt_dep]),
        qt_rcc, qt_dialogs_rcc],
      dependencies: [qt_test_dep, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('window texts', test_window_texts, args: [files('qt/main.cpp')],
      env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'CHIMERA_FILE_CHOOSER=builtin', 'ALSOFT_DRIVERS=null'], timeout: 180)
    # the Emulator menu: only what the core offers, nothing of Chimera's own (issue 428)
    test_emulator_menu = executable(
      'test-emulator-menu',
      ['qt/tests/test_emulator_menu.cpp', qt_rcc],
      dependencies: [qt_test_dep],
      override_options: ['cpp_std=c++20'],
    )
    test('emulator menu', test_emulator_menu, env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software'], timeout: 60)
    # Tools > Core-Specific Tools: every installed core's own tools, by core (owner, 2026-11-01)
    test_core_tools_menu = executable(
      'test-core-tools-menu',
      ['qt/tests/test_core_tools_menu.cpp', qt_rcc],
      dependencies: [qt_test_dep],
      override_options: ['cpp_std=c++20'],
    )
    test('core tools menu', test_core_tools_menu, env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software'], timeout: 60)
    # the piano roll scrolled by a trackpad's small steps (issue 542)
    test_roll_wheel = executable(
      'test-roll-wheel',
      ['qt/tests/test_roll_wheel.cpp', 'qt/piano_roll_item.cpp', 'qt/qml_view_model.cpp', 'qt/theme_palette.cpp',
        qt6.compile_moc(headers: ['qt/piano_roll_item.hpp', 'qt/qml_view_model.hpp', 'qt/theme_palette.hpp'], dependencies: [qt_dep])],
      dependencies: [qt_test_dep, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('roll wheel', test_roll_wheel, env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software'], timeout: 60)
    # the piano roll with more columns than it has room for: those past its
    # edge neither read nor asked of the scripts, the picture the same (issue 568)
    test_roll_paint = executable(
      'test-roll-paint',
      ['qt/tests/test_roll_paint.cpp', 'qt/piano_roll_item.cpp', 'qt/qml_view_model.cpp', 'qt/theme_palette.cpp',
        qt6.compile_moc(headers: ['qt/piano_roll_item.hpp', 'qt/qml_view_model.hpp', 'qt/theme_palette.hpp'], dependencies: [qt_dep])],
      dependencies: [qt_test_dep, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('roll paint', test_roll_paint, env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software'], timeout: 60)
    # the piano roll double-clicked: two presses on a button's cell, so it
    # changes twice, and one marker on a frame number (issue 582)
    test_roll_double_click = executable(
      'test-roll-double-click',
      ['qt/tests/test_roll_double_click.cpp', 'qt/piano_roll_item.cpp', 'qt/qml_view_model.cpp', 'qt/theme_palette.cpp',
        qt6.compile_moc(headers: ['qt/piano_roll_item.hpp', 'qt/qml_view_model.hpp', 'qt/theme_palette.hpp'], dependencies: [qt_dep])],
      dependencies: [qt_test_dep, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('roll double click', test_roll_double_click, env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software'], timeout: 60)
    # the piano roll scrolled along its columns, a cell press picking its
    # frame, a drag past the edge scrolling the rows, the middle button
    # (issue 621); its rows end where the scroll bar along its foot begins
    # (issue 795)
    test_roll_scroll = executable(
      'test-roll-scroll',
      ['qt/tests/test_roll_scroll.cpp', 'qt/piano_roll_item.cpp', 'qt/qml_view_model.cpp', 'qt/theme_palette.cpp',
        qt6.compile_moc(headers: ['qt/piano_roll_item.hpp', 'qt/qml_view_model.hpp', 'qt/theme_palette.hpp'], dependencies: [qt_dep])],
      dependencies: [qt_test_dep, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('roll scroll', test_roll_scroll, env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software'], timeout: 60)
    # the roll over the wiring TAStudio.qml uses: a scroll the person asks for is
    # answered at once, one the view model makes ends a drag that was drawing (issue 659)
    test_roll_wiring = executable(
      'test-roll-wiring',
      ['qt/tests/test_roll_wiring.cpp', 'qt/piano_roll_item.cpp', 'qt/qml_view_model.cpp', 'qt/theme_palette.cpp',
        qt6.compile_moc(headers: ['qt/piano_roll_item.hpp', 'qt/qml_view_model.hpp', 'qt/theme_palette.hpp'], dependencies: [qt_dep])],
      dependencies: [qt_test_dep, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('roll wiring', test_roll_wiring, env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software'], timeout: 60)
    # inline numeric editing inside TAStudio's analog/mouse cells (owner, 2026-12-16, issue 849)
    test_roll_analog_edit = executable(
      'test-roll-analog-edit',
      ['qt/tests/test_roll_analog_edit.cpp', 'qt/piano_roll_item.cpp', 'qt/picture_item.cpp', 'qt/qml_view_model.cpp', 'qt/theme_palette.cpp',
        'qt/key_filter.cpp', 'qt/key_names.cpp', 'qt/menu_letters.cpp',
        'qt/portal_file_chooser.cpp', 'qt/file_places.cpp',
        qt6.compile_moc(headers: ['qt/piano_roll_item.hpp', 'qt/picture_item.hpp', 'qt/qml_view_model.hpp', 'qt/theme_palette.hpp',
          'qt/key_names.hpp', 'qt/menu_letters.hpp', 'qt/clipboard_relay.hpp',
          'qt/portal_file_chooser.hpp', 'qt/file_places.hpp'], dependencies: [qt_dep]),
        qt_rcc, qt_dialogs_rcc],
      dependencies: [qt_test_dep, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('roll analog edit', test_roll_analog_edit,
      args: [synth_unplugged, repo_root / 'tests/synth/roms/gridWalker.testrom', meson.current_build_dir() / 'roll-analog-edit-test'],
      env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'CHIMERA_FILE_CHOOSER=builtin', 'ALSOFT_DRIVERS=null'], timeout: 60)
    # a number prompt has the keyboard when it opens, whatever had it before,
    # and Enter is OK (issue 621)
    test_number_prompt = executable(
      'test-number-prompt',
      ['qt/tests/test_number_prompt.cpp', qt_rcc],
      dependencies: [qt_test_dep],
      override_options: ['cpp_std=c++20'],
    )
    test('number prompt', test_number_prompt, env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'QT_QUICK_CONTROLS_STYLE=Basic'], timeout: 60)
    # a dialog with a field, opened from a right-click menu, has its field
    # ready to type in, its text selected, and Enter is OK (issue 747)
    test_menu_prompts = executable(
      'test-menu-prompts',
      ['qt/tests/test_menu_prompts.cpp', qt_rcc],
      dependencies: [qt_test_dep],
      override_options: ['cpp_std=c++20'],
    )
    # on an X server (Xvfb), where the keyboard moves as on a desktop; skipped
    # without one. Linux only: Windows and macOS have no Xvfb, and the
    # Windows test runner (tools/run-tests.py) counts a skip as a failure
    if host_machine.system() == 'linux'
      test('menu prompts', find_program('python3'), args: [files('qt/tests/x-server-run.py'), test_menu_prompts], timeout: 60)
    endif
    # a key combination goes to the shortcut of the window in front, or the
    # main window's, not to every open window's in turn (issue 754); on an X
    # server, where the keyboard moves between windows as on a desktop
    test_window_shortcuts = executable(
      'test-window-shortcuts',
      ['qt/tests/test_window_shortcuts.cpp', 'qt/shortcut_owners.cpp', qt_rcc],
      dependencies: [qt_test_dep],
      override_options: ['cpp_std=c++20'],
    )
    if host_machine.system() == 'linux'
      test('window shortcuts', find_program('python3'), args: [files('qt/tests/x-server-run.py'), test_window_shortcuts], timeout: 60)
    endif
    # a tooltip over a menu's row is a window of its own, whole and clear of
    # the row; a tooltip in a window stays inside it (issue 756); a recent
    # project opened while its tooltip shows leaves no tooltip window on the
    # screen (issue 791); a recent project's tooltip shows only when the menu
    # cuts its path short (issue 791, 2026-12-10). On an X server (Xvfb),
    # Linux only, as the test above
    # a menu's and a tooltip's own window give back their graphics device,
    # scene and drawing thread once hidden, and draw again when shown (issue
    # 687). On an X server (Xvfb) with Qt's OpenGL devices: Linux only
    test_popup_graphics = executable(
      'test-popup-graphics',
      ['qt/tests/test_popup_graphics.cpp', 'qt/popup_graphics.cpp', 'qt/theme_palette.cpp',
        qt6.compile_moc(headers: ['qt/theme_palette.hpp'], dependencies: [qt_dep]), qt_rcc],
      dependencies: [qt_test_dep],
      override_options: ['cpp_std=c++20'],
    )
    if host_machine.system() == 'linux'
      test('popup graphics', find_program('python3'), args: [files('qt/tests/x-server-run.py'), test_popup_graphics], timeout: 60)
    endif
    test_menu_tooltips = executable(
      'test-menu-tooltips',
      ['qt/tests/test_menu_tooltips.cpp', qt_rcc],
      dependencies: [qt_test_dep],
      override_options: ['cpp_std=c++20'],
    )
    if host_machine.system() == 'linux'
      test('menu tooltips', find_program('python3'), args: [files('qt/tests/x-server-run.py'), test_menu_tooltips], timeout: 60)
    endif
    # a menu, its submenu and a row's tooltip open in front of the window
    # they open from, also after another window and that one were brought to
    # the front (issue 755). On an X server (Xvfb), whose order of windows it
    # reads with xcb: Linux only, where xcb's headers are
    xcb_dep = dependency('xcb', required: false)
    if host_machine.system() == 'linux' and xcb_dep.found()
      test_menu_stacking = executable(
        'test-menu-stacking',
        ['qt/tests/test_menu_stacking.cpp', qt_rcc],
        dependencies: [qt_test_dep, xcb_dep],
        override_options: ['cpp_std=c++20'],
      )
      test('menu stacking', find_program('python3'), args: [files('qt/tests/x-server-run.py'), test_menu_stacking], timeout: 60)
    endif
    # a number box's value is a plain number, every digit of which can be
    # deleted and typed over: no thousands separator in the way (style/SpinBox.qml)
    test_spin_box = executable(
      'test-spin-box',
      ['qt/tests/test_spin_box.cpp', qt_rcc],
      dependencies: [qt_test_dep],
      override_options: ['cpp_std=c++20'],
    )
    test('spin box', test_spin_box, env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software'], timeout: 60)
    # scripts dropped on the Lua Console opened and run, a session read,
    # other files left alone (issue 561)
    test_lua_console_drop = executable(
      'test-lua-console-drop',
      ['qt/tests/test_lua_console_drop.cpp', 'qt/qml_view_model.cpp',
        qt6.compile_moc(headers: ['qt/qml_view_model.hpp'], dependencies: [qt_dep]), qt_rcc, qt_dialogs_rcc],
      dependencies: [qt_test_dep, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('lua console drop', test_lua_console_drop, args: [meson.current_build_dir() / 'lua-console-drop-test'],
      env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'ALSOFT_DRIVERS=null'], timeout: 60)
    # Lua Console Output past 10,000 lines keeps running cleanly with no full model resets (issue 857)
    test_lua_console_output = executable(
      'test-lua-console-output',
      ['qt/tests/test_lua_console_output.cpp', 'qt/qml_view_model.cpp',
        qt6.compile_moc(headers: ['qt/qml_view_model.hpp'], dependencies: [qt_dep]), qt_rcc, qt_dialogs_rcc],
      dependencies: [qt_test_dep, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('lua console output', test_lua_console_output,
      env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'ALSOFT_DRIVERS=null'], timeout: 60)
    # Lua Console > Help > Lua Functions List: resizable columns, horizontal scrollbar, no text under scrollbars (issue 861)
    test_lua_functions_window = executable(
      'test-lua-functions-window',
      ['qt/tests/test_lua_functions_window.cpp', 'qt/qml_view_model.cpp', 'qt/translations.cpp',
        qt6.compile_moc(headers: ['qt/qml_view_model.hpp'], dependencies: [qt_dep]), qt_rcc, qt_dialogs_rcc],
      dependencies: [qt_test_dep, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('lua functions window', test_lua_functions_window,
      env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'ALSOFT_DRIVERS=null'], timeout: 60)
    # a .wch file dropped on RAM Watch opens as File > Open does, asking
    # about unsaved changes first (issue 623)
    test_ram_watch_drop = executable(
      'test-ram-watch-drop',
      ['qt/tests/test_ram_watch_drop.cpp', 'qt/qml_view_model.cpp',
        qt6.compile_moc(headers: ['qt/qml_view_model.hpp'], dependencies: [qt_dep]), qt_rcc, qt_dialogs_rcc],
      dependencies: [qt_test_dep, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('ram watch drop', test_ram_watch_drop, args: [meson.current_build_dir() / 'ram-watch-drop-test'],
      env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'CHIMERA_FILE_CHOOSER=builtin', 'ALSOFT_DRIVERS=null'], timeout: 60)
    # RAM Watch's window: separators span their rows, Edit Separator starts
    # from the separator's text (issue 690); Undo and Redo on their keys (issue 682);
    # every column shown, wider than the window, scrolled sideways (issue 796)
    test_ram_watch_window = executable(
      'test-ram-watch-window',
      ['qt/tests/test_ram_watch_window.cpp', 'qt/qml_view_model.cpp',
        qt6.compile_moc(headers: ['qt/qml_view_model.hpp'], dependencies: [qt_dep]), qt_rcc, qt_dialogs_rcc],
      dependencies: [qt_test_dep, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('ram watch window', test_ram_watch_window,
      env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'CHIMERA_FILE_CHOOSER=builtin', 'ALSOFT_DRIVERS=null'], timeout: 60)
    # the questions asked before the program quits: the project's, then RAM
    # Watch's, the Lua Console's and Macro Input's, answered, cancelled or
    # closed with Escape; a save that fails stops the quit and keeps the
    # window and its changes; the main window's close button; a window that
    # refuses Qt's own quit (user-decided, 2026-12-15)
    test_quit_questions = executable(
      'test-quit-questions',
      ['qt/tests/test_quit_questions.cpp', 'qt/core_windows.cpp', 'qt/qml_view_model.cpp', 'qt/portal_file_chooser.cpp', 'qt/file_places.cpp',
        qt6.compile_moc(headers: ['qt/core_windows.hpp', 'qt/qml_view_model.hpp', 'qt/portal_file_chooser.hpp', 'qt/file_places.hpp'], dependencies: [qt_dep]),
        qt_rcc, qt_dialogs_rcc],
      dependencies: [qt_test_dep, qt_refusing, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('quit questions', test_quit_questions,
      args: [meson.current_build_dir() / 'quit-questions-test', repo_root / 'build/Cores/synth-box.chimeraCore', window_game[0]],
      env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'CHIMERA_FILE_CHOOSER=builtin', 'ALSOFT_DRIVERS=null'], timeout: 120)
    # the Sound Configuration window: a change heard at once, kept by OK and
    # put back by Cancel or by closing the window (issue 813)
    test_sound_window = executable(
      'test-sound-window',
      ['qt/tests/test_sound_window.cpp', 'qt/qml_view_model.cpp',
        qt6.compile_moc(headers: ['qt/qml_view_model.hpp'], dependencies: [qt_dep]), qt_rcc, qt_dialogs_rcc],
      dependencies: [qt_test_dep, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('sound window', test_sound_window,
      env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'CHIMERA_FILE_CHOOSER=builtin', 'ALSOFT_DRIVERS=null'], timeout: 60)
    # Lua's forms: a form's window holds its own controls only, closing one
    # form leaves the other windows as they were, and forms.destroyall builds
    # no window (with 80 forms it ran for minutes, its memory growing by GBs)
    test_lua_forms_window = executable(
      'test-lua-forms-window',
      ['qt/tests/test_lua_forms_window.cpp', 'qt/qml_view_model.cpp',
        qt6.compile_moc(headers: ['qt/qml_view_model.hpp'], dependencies: [qt_dep]), qt_rcc, qt_dialogs_rcc],
      dependencies: [qt_test_dep, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('lua forms window', test_lua_forms_window,
      env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'ALSOFT_DRIVERS=null'], timeout: 60)
    # Locate Project Files: the firmware's name whole at the window's first
    # size, a column's heading dragged makes it narrower or wider, a name cut
    # short shows whole in a tooltip and only then, columns wider than the
    # list scroll sideways (issue 799)
    test_project_files_window = executable(
      'test-project-files-window',
      ['qt/tests/test_project_files_window.cpp', qt_rcc, qt_dialogs_rcc],
      dependencies: [qt_test_dep],
      override_options: ['cpp_std=c++20'],
    )
    test('project files window', test_project_files_window,
      env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'CHIMERA_FILE_CHOOSER=builtin', 'ALSOFT_DRIVERS=null'], timeout: 60)
    # a core's own windows (issue 610): what their locked-down QML engine
    # lets a core's QML reach (core-windows.py writes the cases, listens for
    # anything that gets out), and the synthetic core's window over its view model
    test_core_windows = executable(
      'test-core-windows',
      ['qt/tests/test_core_windows.cpp', 'qt/core_windows.cpp', 'qt/qml_view_model.cpp',
        qt6.compile_moc(headers: ['qt/qml_view_model.hpp', 'qt/core_windows.hpp'], dependencies: [qt_dep]),
        qt6.compile_moc(sources: ['qt/tests/test_core_windows.cpp'], dependencies: [qt_dep])],
      dependencies: [qt_test_dep, qt_refusing, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('core windows', find_program('python3'), args: [files('qt/tests/core-windows.py'), test_core_windows,
      repo_root / 'tests/synth/package-box/windows/Monitor.qml'],
      env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software'], timeout: 120)
    # a project's tool windows and their files said to the session as they
    # change, and opened again from what it gives back (issue 587)
    test_project_windows = executable(
      'test-project-windows',
      ['qt/tests/test_project_windows.cpp', 'qt/project_windows.cpp'],
      dependencies: [qt_test_dep, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('project windows', test_project_windows, args: [meson.current_build_dir() / 'project-windows-test'],
      env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'ALSOFT_DRIVERS=null'], timeout: 60)
    # files dropped on a slot of New Project, every one of them, not only
    # the first (issue 425): the window over the program's view model
    test_new_project_drop = executable(
      'test-new-project-drop',
      ['qt/tests/test_new_project_drop.cpp', 'qt/qml_view_model.cpp', 'qt/portal_file_chooser.cpp', 'qt/file_places.cpp',
        qt6.compile_moc(headers: ['qt/qml_view_model.hpp', 'qt/portal_file_chooser.hpp', 'qt/file_places.hpp'], dependencies: [qt_dep]),
        qt_rcc, qt_dialogs_rcc],
      dependencies: [qt_test_dep, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('new project drop', test_new_project_drop,
      args: [repo_root / 'build/Cores/synth-box.chimeraCore', repo_root / 'tests/synth/roms/gridWalker.testrom',
        meson.current_build_dir() / 'new-project-drop-test', synth_hashed],
      env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'CHIMERA_FILE_CHOOSER=builtin', 'ALSOFT_DRIVERS=null'],
      timeout: 60)
    # the Core Manager's and the Firmware window's rows end where their scroll bar begins (issue 724)
    test_list_rows = executable(
      'test-list-rows',
      ['qt/tests/test_list_rows.cpp', 'qt/qml_view_model.cpp', 'qt/portal_file_chooser.cpp', 'qt/file_places.cpp', 'qt/translations.cpp',
        qt6.compile_moc(headers: ['qt/qml_view_model.hpp', 'qt/portal_file_chooser.hpp', 'qt/file_places.hpp', 'qt/picture_files.hpp'],
          dependencies: [qt_dep]),
        qt_rcc, qt_dialogs_rcc],
      dependencies: [qt_test_dep, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('list rows', test_list_rows,
      args: [repo_root / 'build/Cores/synth-box.chimeraCore', synth_hashed, meson.current_build_dir() / 'list-rows-test'],
      env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'CHIMERA_FILE_CHOOSER=builtin', 'ALSOFT_DRIVERS=null'],
      timeout: 60)
    # Export Core Log's file offered in the open core's own folder of Output (issue 722)
    test_core_log = executable(
      'test-core-log',
      ['qt/tests/test_core_log.cpp', 'qt/qml_view_model.cpp', 'qt/portal_file_chooser.cpp', 'qt/file_places.cpp',
        qt6.compile_moc(headers: ['qt/qml_view_model.hpp', 'qt/portal_file_chooser.hpp', 'qt/file_places.hpp', 'qt/picture_files.hpp'],
          dependencies: [qt_dep]),
        qt_rcc, qt_dialogs_rcc],
      dependencies: [qt_test_dep, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('core log', test_core_log, args: [meson.current_build_dir() / 'core-log-test'],
      env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'CHIMERA_FILE_CHOOSER=builtin', 'ALSOFT_DRIVERS=null'],
      timeout: 60)
    # the compile page while sessions run: its bar and its list (issue 618)
    test_compile_page = executable(
      'test-compile-page',
      ['qt/tests/test_compile_page.cpp', 'qt/qml_view_model.cpp', 'qt/portal_file_chooser.cpp', 'qt/file_places.cpp',
        qt6.compile_moc(headers: ['qt/qml_view_model.hpp', 'qt/portal_file_chooser.hpp', 'qt/file_places.hpp'], dependencies: [qt_dep]),
        qt_rcc, qt_dialogs_rcc],
      dependencies: [qt_test_dep, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('compile page', test_compile_page,
      args: [synth_compile, repo_root / 'tests/synth/roms/gridWalker.testrom', meson.current_build_dir() / 'compile-page-test'],
      env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'CHIMERA_FILE_CHOOSER=builtin', 'ALSOFT_DRIVERS=null'],
      timeout: 120)
    # a tool window brought back, as TAStudio's menu item brings it: shown, no
    # longer minimized, whole on a screen (issue 704)
    test_window_placer = executable(
      'test-window-placer',
      ['qt/tests/test_window_placer.cpp', 'qt/window_placer.cpp', qt6.compile_moc(headers: ['qt/window_placer.hpp'], dependencies: [qt_dep])],
      dependencies: [qt_test_dep, vm_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('window placer', test_window_placer, env: ['QT_QPA_PLATFORM=offscreen'], timeout: 60)
    # TAStudio stays in place when the main window enters or leaves fullscreen (issue 856)
    test_tastudio_fullscreen = executable(
      'test-tastudio-fullscreen',
      ['qt/tests/test_tastudio_fullscreen.cpp', 'qt/piano_roll_item.cpp', 'qt/picture_item.cpp', 'qt/qml_view_model.cpp',
        'qt/theme_palette.cpp', 'qt/portal_file_chooser.cpp', 'qt/file_places.cpp', 'qt/key_names.cpp', 'qt/window_placer.cpp',
        qt6.compile_moc(headers: ['qt/piano_roll_item.hpp', 'qt/picture_item.hpp', 'qt/qml_view_model.hpp',
          'qt/theme_palette.hpp', 'qt/clipboard_relay.hpp', 'qt/portal_file_chooser.hpp', 'qt/file_places.hpp', 'qt/key_names.hpp', 'qt/window_placer.hpp'],
          dependencies: [qt_dep]),
        qt_rcc, qt_dialogs_rcc],
      dependencies: [qt_test_dep, vm_dep, dl_dep],
      override_options: ['cpp_std=c++20'],
      cpp_args: ['-DQT_NO_KEYWORDS'],
    )
    test('tastudio fullscreen', test_tastudio_fullscreen,
      env: ['QT_QPA_PLATFORM=offscreen', 'QT_QUICK_BACKEND=software', 'CHIMERA_FILE_CHOOSER=builtin', 'ALSOFT_DRIVERS=null'], timeout: 60)
  endif
  # single instance mode's hand-over of the files named, in Chimera's payload
  test_single_instance = executable(
    'test-single-instance',
    ['qt/tests/test_single_instance.cpp', 'qt/single_instance.cpp'],
    dependencies: [qt_dep, vm_dep],
    override_options: ['cpp_std=c++20'],
  )
  test('single instance', test_single_instance, timeout: 60)
  # Not a test: what each step of the window's picture costs on a real
  # screen and GPU (tests/perf/picturebench.cpp, issue 568)
  executable(
    'picturebench',
    ['../../tests/perf/picturebench.cpp'],
    dependencies: [qt_dep, vm_dep],
    override_options: ['cpp_std=c++20'],
    cpp_args: ['-DQT_NO_KEYWORDS'],
    build_by_default: false,
  )
  # the MCP server in the window: the witness's agent, reading and then
  # changing the open project through chimera-mcp; the window quits by itself
  if host_machine.system() != 'windows'
    # "off": two tools turned off in the settings before the window starts (issue 732)
    foreach mode : [['', 'mcp window'], ['changes', 'mcp window changes'], ['off', 'mcp window tools off']]
      test(
        mode[1],
        find_program('bash'),
        args: [files('qt/tests/mcp-window.sh'), chimera_qt, meson.project_build_root() / 'chimera-mcp', repo_root,
          meson.current_build_dir() / 'mcp-window-test', mode[0]],
        is_parallel: false,
        timeout: 360,
      )
    endforeach
  endif
endif
