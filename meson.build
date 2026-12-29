# Chimera build: mediated by meson, from a Linux host, for BOTH targets.
#
#   Linux artifacts (.so files and the programs):
#     meson setup build/meson-linux --prefix "$(pwd)/build" --libdir dll
#     meson compile -C build/meson-linux
#     meson install -C build/meson-linux
#
#   Windows artifacts (.dll, cross-built via mingw-w64):
#     meson setup build/meson-windows --prefix "$(pwd)/build" --libdir dll \
#         --cross-file extern/meson/mingw-w64.ini
#     meson compile -C build/meson-windows
#     meson install -C build/meson-windows
#
# Everything is built per target, the window too (with -Dqt_ui, source/ui).
# Per the reproducibility pillar, none of this affects movie determinism; that
# belongs to core packages.
project(
  'chimera',
  ['c', 'cpp'],
  version: '0.1',
  default_options: ['buildtype=release', 'cpp_std=c++17'],
  meson_version: '>=1.3',
)

fs = import('fs')
host_windows = host_machine.system() == 'windows'
host_macos = host_machine.system() == 'darwin'
# what a shared library is called on the target: .dll, .dylib or .so
shlib_ext = 'so'
if host_windows
  shlib_ext = 'dll'
elif host_macos
  shlib_ext = 'dylib'
endif
repo_root = meson.project_source_root()
# A build for another system than the one it runs on (Windows, from Linux)
# cannot run its tests. An x86-64 build for macOS, made on either kind of Mac,
# can: Rosetta 2 runs it, so it is tested as a native one.
cross_build_for_other_os = meson.is_cross_build() and not (host_macos and meson.can_run_host_binaries())

cc = meson.get_compiler('c')
m_dep = cc.find_library('m', required: false)
dl_dep = cc.find_library('dl', required: false)
thread_dep = dependency('threads')

# ---------------------------------------------------------------------------
# chimera_crash: the crash note a Windows fast-fail cannot stop (in-repo source;
# runs inside WerFault.exe, never in Chimera - see source/crash/chimera_crash.c)
# ---------------------------------------------------------------------------
if host_windows
  # the GL calls in a note are named from the same master list the bridge numbers by
  chimera_crash_gl_names = custom_target('chimera-crash-gl-names',
    output: 'gl_names.h',
    command: [find_program('python3'), files('source/crash/gen-gl-names.py'),
      files('extern/chimera-common-minibox/source/gl/gl-entry-points.txt'), '@OUTPUT@'])
  # and the Vulkan ones from the Vulkan bridge's list (chimera issues 276, 278)
  chimera_crash_vk_names = custom_target('chimera-crash-vk-names',
    output: 'vk_names.h',
    command: [find_program('python3'), files('source/crash/gen-vk-names.py'),
      files('extern/chimera-common-minibox/source/vk/vk-entry-points.txt'), '@OUTPUT@'])
  shared_library(
    'chimera_crash',
    ['source/crash/chimera_crash.c', chimera_crash_gl_names, chimera_crash_vk_names],
    name_prefix: '',
    dependencies: [cc.find_library('dbghelp'), cc.find_library('psapi')],
    install: true,
    install_dir: 'dll',
  )
endif

# ---------------------------------------------------------------------------
# The libraries Chimera carries in extern/ and builds itself. -Dsystem_libraries
# names the ones to take from the system instead, for a distribution's package:
# those are neither built nor installed, and their submodules are not needed.
# ---------------------------------------------------------------------------
system_libraries = get_option('system_libraries')
if system_libraries.length() > 0 and (host_windows or host_macos)
  error('system_libraries is for Linux: the Windows and macOS builds carry their own libraries')
endif

# ---------------------------------------------------------------------------
# lua54: the Lua 5.4 runtime (stock upstream sources, pinned submodule)
# ---------------------------------------------------------------------------
if 'lua' in system_libraries
# (each distribution has its own name for it; 5.5 is another language version)
lua54_dep = dependency('lua54', 'lua5.4', 'lua-5.4', 'lua', version: ['>=5.4', '<5.5'])
else
lua_src = []
foreach f : [
  'lapi', 'lauxlib', 'lbaselib', 'lcode', 'lcorolib', 'lctype', 'ldblib',
  'ldebug', 'ldo', 'ldump', 'lfunc', 'lgc', 'linit', 'liolib', 'llex',
  'lmathlib', 'lmem', 'loadlib', 'lobject', 'lopcodes', 'loslib', 'lparser',
  'lstate', 'lstring', 'lstrlib', 'ltable', 'ltablib', 'ltm', 'lundump',
  'lutf8lib', 'lvm', 'lzio',
]
  lua_src += files('extern/lua' / f + '.c')
endforeach
lua_args = ['-DLUA_USE_LINUX']
if host_windows
  lua_args = ['-DLUA_BUILD_AS_DLL']
elif host_macos
  lua_args = ['-DLUA_USE_MACOSX']
endif
lua54 = shared_library(
  'lua54',
  lua_src,
  name_prefix: host_windows ? '' : 'lib',
  c_args: lua_args,
  dependencies: [m_dep, dl_dep],
  install: true,
  install_dir: 'dll',
)
lua54_dep = declare_dependency(link_with: lua54, include_directories: include_directories('extern/lua'))
endif

# ---------------------------------------------------------------------------
# e_sqlite3: SQLite with the canonical SQLitePCLRaw configuration
# ---------------------------------------------------------------------------
if 'sqlite' in system_libraries
sqlite_dep = dependency('sqlite3')
else
sqlite_args = [
  '-DSQLITE_ENABLE_COLUMN_METADATA', '-DSQLITE_ENABLE_FTS3_PARENTHESIS',
  '-DSQLITE_ENABLE_FTS4', '-DSQLITE_ENABLE_FTS5', '-DSQLITE_ENABLE_JSON1',
  '-DSQLITE_ENABLE_MATH_FUNCTIONS', '-DSQLITE_ENABLE_RTREE',
  '-DSQLITE_ENABLE_SNAPSHOT', '-DSQLITE_DEFAULT_FOREIGN_KEYS=1',
]
if host_windows
  sqlite_args += '-DSQLITE_API=__declspec(dllexport)'
endif
e_sqlite3_lib = shared_library(
  'e_sqlite3',
  files('extern/sqlite3/sqlite3/sqlite3.c'),
  name_prefix: host_windows ? '' : 'lib',
  c_args: sqlite_args,
  dependencies: [m_dep, dl_dep, thread_dep],
  install: true,
  install_dir: 'dll',
)
sqlite_dep = declare_dependency(link_with: e_sqlite3_lib, include_directories: include_directories('extern/sqlite3/sqlite3'))
endif

# ---------------------------------------------------------------------------
# zstd: savestate compression; upstream's own meson build, nested
# ---------------------------------------------------------------------------
nested_tool = files('extern/meson/nested-build.sh')
# The three nested builds below are asked at every build (build_always_stale):
# meson cannot see their sources, so a bump of the submodule left the old
# library in an existing build directory. Each sub-build is incremental and
# reconfigures itself when its own build files change, so asking costs a
# no-op there, and the library is copied out only when it changed.
# Each is built for the OS and the CPU this build is for: the cross file of the
# same pair (a native Linux build needs none).
host_arm64 = host_machine.cpu_family() == 'aarch64'
cross_arg = ''
if host_windows
  cross_arg = '--cross-file=' + repo_root / (host_arm64 ? 'extern/meson/mingw-w64-aarch64.ini' : 'extern/meson/mingw-w64.ini')
elif host_macos
  cross_arg = '--cross-file=' + repo_root / (host_arm64 ? 'extern/meson/macos-aarch64.ini' : 'extern/meson/macos-x86_64.ini')
endif
# macOS: the nested cmake builds are told the processor, or they build the
# machine's own, which may be the other one (an x86-64 build on an Apple
# silicon Mac would get arm64 libraries Rosetta cannot load)
cmake_platform_args = []
if host_macos
  cmake_platform_args = ['-DCMAKE_OSX_ARCHITECTURES=' + (host_arm64 ? 'arm64' : 'x86_64'), '-DCMAKE_OSX_DEPLOYMENT_TARGET=14.4']
endif
zstd_out = host_windows ? 'libzstd.dll' : 'libzstd.' + shlib_ext
# zstd's build hides every symbol and marks its API for export only under
# MSVC. GCC for Windows ignores "hidden" and exports everything; clang
# (llvm-mingw, Windows on arm64) does not, and the library exported nothing.
# zstd's own switch marks the API.
zstd_extra = (host_windows and host_arm64) ? ['-Dc_args=-DZSTD_DLL_EXPORT=1'] : []
# zstd, SDL3 and OpenAL are opened when Chimera runs, not linked. The system's
# are asked for here all the same, so that a missing one stops the build
# rather than leaving a Chimera without gamepads or sound
zstd_args = []
if 'zstd' in system_libraries
dependency('libzstd')
zstd_args = ['-DCHIMERA_SYSTEM_ZSTD']
else
custom_target(
  'zstd',
  output: zstd_out,
  build_always_stale: true,
  command: [
    nested_tool, 'meson',
    repo_root / 'extern/zstd/build/meson',
    '@OUTDIR@' / 'zstd-build',
    '@OUTPUT@',
    cross_arg,
    '-Dbin_programs=false', '-Dbin_tests=false', '-Dbin_contrib=false',
  ] + zstd_extra,
  console: true,
  install: true,
  install_dir: 'dll',
)
endif

# ---------------------------------------------------------------------------
# SDL3 + OpenAL Soft: cmake-driven, via the wrapper script
# ---------------------------------------------------------------------------
cmake_toolchain = ''
if host_windows
  cmake_toolchain = repo_root / (host_arm64 ? 'extern/meson/mingw-toolchain-aarch64.cmake' : 'extern/meson/mingw-toolchain.cmake')
endif
if 'sdl3' in system_libraries
dependency('sdl3')
else
custom_target(
  'sdl3',
  output: host_windows ? 'SDL3.dll' : 'libSDL3.' + shlib_ext,
  build_always_stale: true,
  command: [
    nested_tool, 'cmake',
    repo_root / 'extern/SDL3',
    '@OUTDIR@' / 'sdl3-build',
    '@OUTPUT@',
    cmake_toolchain,
  ] + cmake_platform_args,
  console: true,
  install: true,
  install_dir: 'dll',
)
endif
# macOS: CoreAudio and nothing else - not the backends (and D-Bus, for rtkit)
# a development machine's Homebrew offers, which would tie the library to
# Homebrew and put Homebrew's headers ahead of OpenAL's own fmt
openal_platform_args = []
if host_macos
  openal_platform_args = ['-DALSOFT_REQUIRE_COREAUDIO=ON', '-DALSOFT_RTKIT=OFF',
    '-DALSOFT_BACKEND_PORTAUDIO=OFF', '-DALSOFT_BACKEND_PULSEAUDIO=OFF',
    '-DALSOFT_BACKEND_PIPEWIRE=OFF', '-DALSOFT_BACKEND_JACK=OFF',
    '-DALSOFT_BACKEND_SDL2=OFF', '-DALSOFT_BACKEND_SDL3=OFF']
endif
# Windows: its own backends (WASAPI, DirectSound, WinMM) and nothing else. A
# Windows build made on Linux would otherwise find the Linux machine's
# PipeWire, PulseAudio or JACK headers and fail to compile them with mingw
if host_windows
  openal_platform_args = ['-DALSOFT_RTKIT=OFF',
    '-DALSOFT_BACKEND_PORTAUDIO=OFF', '-DALSOFT_BACKEND_PULSEAUDIO=OFF',
    '-DALSOFT_BACKEND_PIPEWIRE=OFF', '-DALSOFT_BACKEND_JACK=OFF',
    '-DALSOFT_BACKEND_ALSA=OFF', '-DALSOFT_BACKEND_OSS=OFF',
    '-DALSOFT_BACKEND_SDL2=OFF', '-DALSOFT_BACKEND_SDL3=OFF']
endif
if 'openal' in system_libraries
dependency('openal')
else
custom_target(
  'openal',
  output: host_windows ? 'OpenAL32.dll' : 'libopenal.' + shlib_ext,
  build_always_stale: true,
  command: [
    nested_tool, 'cmake',
    repo_root / 'extern/openal-soft',
    '@OUTDIR@' / 'openal-build',
    '@OUTPUT@',
    cmake_toolchain,
    '-DALSOFT_UTILS=OFF', '-DALSOFT_EXAMPLES=OFF', '-DALSOFT_TESTS=OFF',
    '-DLIBTYPE=SHARED',
  ] + cmake_platform_args + openal_platform_args,
  console: true,
  install: true,
  install_dir: 'dll',
)
endif

# ---------------------------------------------------------------------------
# libminiboxhost: the miniBox waterbox host (from the extern/chimera-common-minibox submodule).
# Chimera is waterbox-only: this host loads every core's core.wbx, so it ships
# with the frontend. It is self-contained C (no external deps, no guest
# toolchain), so we compile it directly here rather than driving miniBox's own
# meson build - the guest toolchain (musl) is a core-author kit, never built here.
# ---------------------------------------------------------------------------
minibox_host = repo_root / 'extern/chimera-common-minibox/source/host'
minibox_host_src = files(
  minibox_host / 'diag.c',
  minibox_host / 'sha256.c',
  minibox_host / 'memblock.c',
  minibox_host / 'tripguard.c',
  minibox_host / 'context.c',
  minibox_host / 'elf.c',
  minibox_host / 'fs.c',
  minibox_host / 'kept.c',
  minibox_host / 'host.c',
  minibox_host / 'threading.c',
  minibox_host / 'cinterface.c',
)
if host_windows
  minibox_host_src += files(minibox_host / 'pal_win.c')
elif host_macos
  minibox_host_src += files(minibox_host / 'pal_darwin.c')
else
  minibox_host_src += files(minibox_host / 'pal_linux.c')
endif
# The machine's own code - the interop area and the guarded call - is written
# for the CPU the host runs on (as miniBox's source/host/meson.build selects it).
if host_machine.cpu_family() == 'aarch64'
  minibox_host_src += files(minibox_host / 'interop_aarch64.S', minibox_host / 'guarded_aarch64.S')
elif host_machine.cpu_family() == 'x86_64'
  minibox_host_src += files(minibox_host / 'interop_bin.c', minibox_host / 'guarded.S',
                            minibox_host / 'calling_convention_adapters.c')
else
  error('miniBox runs on x86-64 and aarch64 only, not ' + host_machine.cpu_family())
endif
# Provenance compiled into the host, matching what miniBox's own build stamps: the
# frontend shows it and a movie records it, so every binary in the emulation path can
# say where it came from. Inputs only, never a timestamp.
#
# Read at every build (vcs_tag), not when meson configured: a pull and a compile
# kept reporting the commit the build directory was set up at. "-dirty" marks a
# build of a tree with uncommitted changes. A pattern no tag has makes describe
# answer with the commit alone.
minibox_commit_h = vcs_tag(
  command: ['git', '-C', repo_root / 'extern/chimera-common-minibox', 'describe',
    '--always', '--abbrev=12', '--dirty', '--match=chimera-no-tag-has-this-name'],
  input: 'source/engine/source/build_commit.h.in',
  output: 'mb_build_commit.h',
  replace_string: '@COMMIT@',
  fallback: 'unknown',
)
minibox_build_os = run_command(
  'sh', '-c', '. /etc/os-release 2>/dev/null && printf "%s %s" "$ID" "$VERSION_ID" || uname -s',
  check: false).stdout().strip()

shared_library(
  'miniboxhost',
  minibox_host_src + [minibox_commit_h],
  name_prefix: 'lib',  # libminiboxhost.{so,dll} on both targets (the adapter resolves this name)
  include_directories: include_directories('extern/chimera-common-minibox/source/host'),
  c_args: [
    '-fno-strict-aliasing',
    '-include', meson.current_build_dir() / 'mb_build_commit.h',
    '-DMB_BUILD_COMMIT=CE_GENERATED_BUILD_COMMIT',
    '-DMB_BUILD_COMPILER="' + meson.get_compiler('c').get_id() + ' ' + meson.get_compiler('c').version() + '"',
    '-DMB_BUILD_OS="' + minibox_build_os + '"',
  ],
  dependencies: [dl_dep, thread_dep],
  gnu_symbol_visibility: 'default',
  install: true,
  install_dir: 'dll',
)

# ---------------------------------------------------------------------------
# libchimera: the engine, everything functional under Chimera's window. Its C
# ABI in engine/include/chimera/engine.h is a frozen spec.
# ---------------------------------------------------------------------------
engine_inc = include_directories('source/engine/include')
# the two libraries the engine carries in its own source (extern/), included
# by name ("cJSON.h", "miniz.h") through these folders. A path such as
# "../../extern/cjson/cJSON.h" was found only through the build folder's own
# place in the tree, so a build folder anywhere but build/<name> did not
# compile (issue 793).
engine_vendored_inc = include_directories('extern/cjson', 'extern/miniz')
engine_src = files(
  'source/engine/source/engine.cpp',
  'source/engine/source/fixed_memory.cpp',
  'source/engine/source/cache_bridge.cpp',
  'source/engine/source/movie_log.cpp',
  'source/engine/source/state_format.cpp',
  'source/engine/source/zstd_dyn.cpp',
  'source/engine/source/sha1.cpp',
  'source/engine/source/progress.cpp',
  'source/engine/source/firmware.cpp',
  'source/engine/source/conditions.cpp',
  'source/engine/source/machine_settings.cpp',
  'source/engine/source/manifest_util.cpp',
  'source/engine/source/project.cpp',
  'source/engine/source/file_io.cpp',
  'source/engine/source/package.cpp',
  'source/engine/source/host_dyn.cpp',
  'source/engine/source/movie_entry.cpp',
  'source/engine/source/control_names.cpp',
  'source/engine/source/session.cpp',
  'source/engine/source/resampler.cpp',
  'source/engine/source/core_log.cpp',
  'source/engine/source/state_history.cpp',
  'source/engine/source/work_thread.cpp',
  'source/engine/source/media_maker.cpp',
  'source/engine/source/media_iso.cpp',
  'source/engine/source/media_fat12.cpp',
  'source/engine/source/gl_bridge.cpp',
  'source/engine/source/ram_search.cpp',
  'source/engine/source/average_fps.cpp',
  'source/engine/source/compile_sessions.cpp',
  'source/engine/source/host_machine.cpp',
  'source/engine/source/performance_cores.cpp',
  'source/engine/source/kept_pictures.cpp',
  'source/engine/source/band_pool.cpp',
  'source/engine/source/game_properties.cpp',
  'source/engine/source/local_pipe.cpp',
  'source/engine/source/mcp.cpp',
  'source/engine/source/mcp_local.cpp',
  'source/engine/source/mcp_pixels.cpp',
  'source/engine/source/language.cpp',
  'source/engine/source/core_functions.cpp',
  'extern/miniz/miniz.c',  # vendored (MIT): zip files (packages, projects, Media Maker) and the MCP server's PNG pictures
  'extern/cjson/cJSON.c',  # vendored (MIT): bundle JSON
)
# Provenance: this repo's commit, since the engine lives in-tree. Inputs only.
# Read at every build, as the host's is above: it is in every state file the
# engine writes (state_format.cpp) and in ce_build_info.
engine_commit_h = vcs_tag(
  command: ['git', '-C', repo_root, 'describe',
    '--always', '--abbrev=12', '--dirty', '--match=chimera-no-tag-has-this-name'],
  input: 'source/engine/source/build_commit.h.in',
  output: 'ce_build_commit.h',
  replace_string: '@COMMIT@',
  fallback: 'unknown',
)
engine_src += [engine_commit_h]
# Chimera's language tables, one file per language beside the engine
subdir('languages')
engine_build_args = [
  '-I' + repo_root / 'extern/chimera-common-minibox/source/cache',
  '-include', meson.current_build_dir() / 'ce_build_commit.h',
  '-DCE_BUILD_COMMIT=CE_GENERATED_BUILD_COMMIT',
  # where the tree is, for the one test that reads it: test_state_format checks
  # the sandbox's own magic strings still say what the state layout claims
  '-DCE_REPO_ROOT="' + repo_root + '"',
  '-DCE_BUILD_COMPILER="' + meson.get_compiler('cpp').get_id() + ' ' + meson.get_compiler('cpp').version() + '"',
  '-DCE_BUILD_OS="' + minibox_build_os + '"',
  # miniz's zlib-name-compat macros (#define compress mz_compress) leak into
  # everything that includes it; we use the mz_ names
  '-DMINIZ_NO_ZLIB_COMPATIBLE_NAMES',
  # cJSON reads and writes numbers with strtod and sprintf, which use the
  # decimal separator of the process's locale. Built this way it asks the
  # locale what that is and translates, so JSON is always written and read
  # with a dot. A frontend may put the process in the user's locale (Qt
  # does); with a decimal comma, "0.5" in a core's declarations did
  # not parse and a fraction was written as "0,5" (issue 244).
  '-DENABLE_LOCALES',
  # the ce_ ABI is exported explicitly (see engine.h); cJSON must not export
  # its own symbols, which on mingw would also disable auto-exports
  '-DCHIMERA_BUILDING',
  '-DCJSON_HIDE_SYMBOLS',
]

# The GPU bridge (docs/gpu-bridge.md): a real GL context in the engine, so a
# sandboxed core's renderer can drive a GPU instead of a software rasteriser.
# Opt in - it is the one part of the engine that depends on the machine it runs
# on, and a core drawn this way is no longer deterministic.
gl_bridge = get_option('gl_bridge')
gl_bridge_src = []
gl_bridge_deps = []
if gl_bridge
  # Both halves of the bridge are generated from miniBox's master list, which
  # is where the numbering lives so that every core and this host agree.
  gl_bridge_gen = custom_target('ce-gl-bridge',
    output: ['gl-bridge-host.inc', 'gl-bridge-ops.h', 'gl-bridge-guest.cpp'],
    command: [find_program('python3'),
      repo_root / 'extern/chimera-common-minibox/source/gl/gen-gl-bridge.py',
      repo_root / 'extern/glad/include/glad/gl.h',
      repo_root / 'extern/chimera-common-minibox/source/gl/gl-entry-points.txt',
      '@OUTDIR@'],
    # the list and the generator are inputs: without saying so, appending an
    # entry point leaves the host still answering the old numbering
    depend_files: [
      files('extern/chimera-common-minibox/source/gl/gl-entry-points.txt'),
      files('extern/chimera-common-minibox/source/gl/gen-gl-bridge.py'),
      # and the header it reads the signatures from: a glad bump otherwise
      # left the old generated code in an existing build directory
      files('extern/glad/include/glad/gl.h'),
    ])

  gl_bridge_src = [gl_bridge_gen[0], files('extern/glad/src/gl.c')]
  engine_build_args += ['-DCE_GL_BRIDGE',
    '-I' + repo_root / 'extern/glad/include',
    '-I' + repo_root / 'extern/chimera-common-minibox/source/gl',
    '-I' + meson.current_build_dir()]

  if host_windows
    gl_bridge_src += files('extern/glad/src/wgl.c')
    gl_bridge_deps = [meson.get_compiler('cpp').find_library('opengl32', required: true)]
  elif host_macos
    # CGL, from the OpenGL framework (deprecated by Apple, still there)
    gl_bridge_deps = [dependency('appleframeworks', modules: ['OpenGL'])]
    engine_build_args += ['-DGL_SILENCE_DEPRECATION']
  else
    gl_bridge_deps = [meson.get_compiler('cpp').find_library('EGL', required: true)]
  endif

  # The Vulkan bridge, for a core whose renderer has no OpenGL. Its host half
  # is miniBox's own file - one implementation for the frontend and for a
  # core's test runner - with its dispatch generated here from the registry
  # miniBox carries. It links against nothing: the machine's Vulkan loader is
  # looked for when a core asks, so a machine without one runs everything
  # else.
  vk_bridge_dir = repo_root / 'extern/chimera-common-minibox/source/vk'
  vk_headers_dir = repo_root / 'extern/chimera-common-minibox/extern/vulkan-headers'
  vk_bridge_gen = custom_target('ce-vk-bridge',
    output: ['vk-bridge-ops.h', 'vk-bridge-guest.c', 'vk-bridge-host.inc'],
    command: [find_program('python3'),
      vk_bridge_dir / 'gen-vk-bridge.py',
      vk_headers_dir / 'registry/vk.xml',
      vk_bridge_dir / 'vk-entry-points.txt',
      '@OUTDIR@'],
    depend_files: [
      files('extern/chimera-common-minibox/source/vk/vk-entry-points.txt'),
      files('extern/chimera-common-minibox/source/vk/gen-vk-bridge.py'),
      files('extern/chimera-common-minibox/extern/vulkan-headers/registry/vk.xml'),
    ])
  gl_bridge_src += [vk_bridge_gen[0], vk_bridge_gen[2],
    files('extern/chimera-common-minibox/source/vk/vk-host.c')]
  engine_build_args += ['-DCE_VK_BRIDGE',
    '-I' + vk_bridge_dir,
    '-I' + vk_headers_dir / 'include']
endif
# The engine is compiled ONCE, into a static library, and that is linked
# whole into libchimera, the tools and every test. Each of them used to list
# the engine's sources as its own, so a full build compiled every one of them
# 29 times (about 2300 s of CPU, 6.4 s for each copy of session.cpp).
# link_whole keeps every object, as compiling them in did: nothing that only
# registers itself is dropped by the linker.
engine_generated = [engine_commit_h]   # headers the engine's users include too
if gl_bridge
  engine_generated += [gl_bridge_gen[1], vk_bridge_gen[0]]
endif
engine_lib = static_library(
  'chimera_engine',
  engine_src + gl_bridge_src,
  include_directories: [engine_inc, engine_vendored_inc],
  cpp_args: engine_build_args + zstd_args,
  c_args: engine_build_args,
  dependencies: [dl_dep] + gl_bridge_deps,
  pic: true,
  gnu_symbol_visibility: 'default',
)
engine_dep = declare_dependency(
  link_whole: engine_lib,
  sources: engine_generated,
  include_directories: [engine_inc, engine_vendored_inc],
  dependencies: [dl_dep] + gl_bridge_deps,  # zstd_dyn loads libzstd from beside the library, or the system's
)
chimera_shared = shared_library(
  'chimera',
  name_prefix: 'lib',  # libchimera.{so,dll} on both targets (the frontend resolves this name)
  dependencies: [engine_dep],
  gnu_symbol_visibility: 'default',
  install: true,
  install_dir: 'dll',
)
chimera_run = executable(
  'chimera-run',
  ['source/engine/tools/chimera-run.cpp'],
  include_directories: engine_inc,
  cpp_args: engine_build_args,
  c_args: engine_build_args,
  dependencies: [engine_dep],
  # CommandLineToArgvW: the tool takes its arguments from the wide command line on Windows.
  # The compiler's runtime is linked in: in a bundle the program is in bin\, and
  # Windows does not look for its DLLs in lib\ (issue 565)
  link_args: host_machine.system() == 'windows' ? ['-lshell32', '-static'] : [],
  install: true,
  install_dir: 'dll',  # beside libminiboxhost + libzstd, which it loads from its own directory
)
# The program an AI agent's program starts to reach a running Chimera
# (docs/mcp-server.md). It talks on its standard input and output and passes
# each call to Chimera over a local pipe; it opens no socket.
executable(
  'chimera-mcp',
  ['source/engine/tools/chimera-mcp.cpp'],
  include_directories: engine_inc,
  cpp_args: engine_build_args,
  c_args: engine_build_args,
  dependencies: [engine_dep],
  # on Windows the compiler's runtime is linked in: the agent's program starts
  # it from wherever it is, with no folder of Chimera's DLLs on its PATH
  link_args: host_machine.system() == 'windows' ? ['-static'] : [],
  install: true,
  install_dir: 'dll',
)


if not cross_build_for_other_os
  # Not a test: what a captured frame costs when the budget is full and
  # stretches are going to disk, in line and on the writer. Built with the
  # tests because it needs the engine; run by tests/perf/run-spillbench.sh.
  executable(
    'spillbench',
    ['tests/perf/spillbench.cpp'],
    include_directories: engine_inc,
    cpp_args: engine_build_args,
    c_args: engine_build_args,
    dependencies: [engine_dep],
    build_by_default: false,
  )

  # no text written in the code: every text a person reads is a key in the
  # language tables (docs/translations.md, owner 2026-10-28)
  test('texts', find_program('python3'), args: [files('tools/check-texts.py'), meson.project_source_root()])
  # an include that climbs folders is there from its own file, not only from a
  # build folder two levels down (issue 793)
  test('includes', find_program('python3'), args: [files('tools/check-includes.py'), meson.project_source_root()])
  # every change to the machine that its movie does not hold goes through one
  # engine function, which records it (user-decided, 2026-12-02)
  test('machine changes', find_program('python3'), args: [files('tools/check-machine-changes.py'), meson.project_source_root()])
  # the synthetic core's: every key its code returns is in its table
  test('synth_texts', find_program('python3'),
    args: [files('tools/check-core-texts.py'), meson.project_source_root() / 'tests/synth/package-box'])

endif

# The engine's tests, for every system the engine is built for. A build for
# another system than the one it is made on (Windows, from Linux) cannot run
# them where it is made: tools/export-tests.py lists them with their files,
# and tools/run-tests.py runs that list on a machine of that system (the
# Windows CI jobs, x64 and arm64).
foreach engine_test : ['sha1', 'movie_log', 'movie_entry', 'control_names', 'state_format', 'package', 'project', 'firmware', 'state_history', 'media', 'gl_flight', 'gl_sync', 'gl_buffer_pool', 'stride_tuner', 'plain_numbers', 'greenzone_shape', 'ram_search', 'kept_pictures', 'game_properties', 'mcp', 'average_fps', 'compile_sessions', 'host_machine', 'performance_cores', 'utf8_paths', 'compile_cache', 'work_thread', 'guest_calls', 'gl_session', 'gl_profile', 'resampler', 'language', 'core_functions']
  engine_test_exe = executable(
    'test_' + engine_test,
    ['source/engine/tests/test_' + engine_test + '.cpp'],
    include_directories: engine_inc,
    cpp_args: engine_build_args + ['-UNDEBUG'],  # these tests ARE asserts
    c_args: engine_build_args,
    dependencies: [engine_dep],
  )
  test(
    'engine_' + engine_test,
    engine_test_exe,
    # (a test that packs states finds libzstd the way the shipped library
    # does: beside its own binary, which in the build dir it is)
    # RAM search takes 9 s here and 28 to 30 s on a CI runner; the state
    # history, which writes and removes many spill files, 5 s here and 13 s
    # on GitHub's Windows runner, where it once ran past 30 s (2026-11-08)
    timeout: engine_test in ['ram_search', 'state_history'] ? 120 : 30,
  )
  # the MCP link's greetings (2026-12-03): a test of their own, the same program
  if engine_test == 'mcp'
    test('engine_mcp_greetings', engine_test_exe, args: ['--greetings'], timeout: 30)
    # and lines sent in part (2026-12-05)
    test('engine_mcp_partly_sent', engine_test_exe, args: ['--partly-sent'], timeout: 30)
    # and calls nobody waits for any more (issue 808)
    test('engine_mcp_let_go', engine_test_exe, args: ['--let-go'], timeout: 30)
  endif
  # the GL bridge with its waits for the card turned off (CHIMERA_GL_SETTLED=0)
  if engine_test == 'gl_session'
    test('engine_gl_session_unsettled', engine_test_exe, args: ['--unsettled'], timeout: 30)
  endif
endforeach

# Chimera's window (Qt 6.12, issue 142): source/ui/meson.build
if get_option('qt_ui').allowed()
  subdir('source/ui')
endif

# Every test plays its sound to OpenAL's device that plays to nowhere, as
# the witness does (run-witness.sh) and as the sound tests already ask: no
# test listens, and no test should depend on the sound devices, or the sound
# server, of the machine it runs on
add_test_setup('default', env: ['ALSOFT_DRIVERS=null'], is_default: true)
