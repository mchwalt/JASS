cmake_minimum_required(VERSION 3.22)
# App version = CalVer YYYY.MM.MICRO (single source of truth). CMake project(VERSION)
# only accepts numeric components, so the month is unpadded here (2026.7.0); the UI
# zero-pads it for display (2026.07.0) — see Source/Version.h. JUCE surfaces this as
# ProjectInfo::versionString and as the plugin version (host-reported for VST3).
#
# The CI release pipeline (Story 9.3) overrides the MICRO/date at configure time via
# -DJASS_CALVER=YYYY.M.MICRO so release artifacts carry the exact per-merge CalVer,
# WITHOUT committing a bump back to main. Local/dev builds use the default below.
#
# A local build takes the version of the latest release tag (vYYYY.MM.MICRO) at configure time.
# Until 2026-12-28 the default was a constant that nobody bumped - the CI never commits one - so
# every local build, and the VST3 it installs, announced a version months old (2026.8.4 here,
# 2026.10.1 from a stale cache entry) to the title line and to the host. The constant below is
# only the fallback for a tree without git or tags. A local build is AHEAD of the tag it names;
# the number says 'based on that release', it does not say 'is that release'.
if(NOT DEFINED JASS_CALVER)
    set(JASS_CALVER "2026.12.6")
    find_package(Git QUIET)
    if(GIT_FOUND)
        # Not 'git describe': the release tags sit on main's merge commits, which develop's tip
        # does not reach - describe answered v2026.08.13 there. The highest tag by version it is.
        execute_process(COMMAND "${GIT_EXECUTABLE}" for-each-ref --sort=-v:refname --count=1
                                "--format=%(refname:short)" "refs/tags/v[0-9]*"
                        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                        OUTPUT_VARIABLE JASS_GIT_TAG OUTPUT_STRIP_TRAILING_WHITESPACE
                        ERROR_QUIET RESULT_VARIABLE JASS_GIT_RC)
        if(JASS_GIT_RC EQUAL 0 AND JASS_GIT_TAG MATCHES "^v([0-9]+)\\.0*([0-9]+)\\.0*([0-9]+)$")
            set(JASS_CALVER "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}.${CMAKE_MATCH_3}")
        endif()
    endif()
    message(STATUS "JASS version (local build, from the latest release tag): ${JASS_CALVER}")
endif()
project(JASS VERSION ${JASS_CALVER})

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_subdirectory(JUCE)

# Identity a host and the Windows file properties show (maintainer 2026-10-11: "Icon und die
# ueblichen Informationen wie Autor, Copyright, Version"). COMPANY_NAME is the VST3 vendor and
# the exe/DLL CompanyName; COMPANY_COPYRIGHT lands in LegalCopyright; the icon PNGs become the
# exe/DLL icon (juceaide builds the .ico). The plugin IDs (manufacturer + plugin code) are
# untouched, so hosts keep recognising JASS in saved projects. The version is project(VERSION)
# above, CalVer.
juce_add_plugin(JASS
    COMPANY_NAME "Michael Walter"
    COMPANY_COPYRIGHT "Copyright (C) 2026 Michael Walter. Licensed under the AGPL-3.0."
    COMPANY_WEBSITE "https://github.com/mchwalt/JASS"
    BUNDLE_ID "com.mchwalt.jass"
    DESCRIPTION "JASS - a modular synth rack with step sequencer and drum grid"
    ICON_BIG   "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Icon/jass_512.png"
    ICON_SMALL "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Icon/jass_64.png"
    PLUGIN_MANUFACTURER_CODE Synt
    PLUGIN_CODE Syn1
    FORMATS Standalone VST3
    PRODUCT_NAME "JASS"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
)

target_sources(JASS PRIVATE
    # Plugin core
    Source/PluginProcessor.cpp

    # Control channel (Story 19.1): drive the standalone from outside (off unless control.json)
    Source/Control/ControlChannel.cpp
    Source/Control/ControlCommands.cpp

    # UI
    Source/UI/PluginEditor.cpp

    # UI rack framework
    Source/UI/rack/ModuleFrame.cpp
    Source/UI/rack/Rack.cpp
    Source/UI/rack/SynthyLookAndFeel.cpp

    # Module specs (declarative modules → APVTS params + rack descriptors)
    Source/Modules/ModuleRegistry.cpp
    Source/Modules/ModuleBuild.cpp   # Story 2.5: the one generic path spec -> bind -> rack descriptor

    # Audio engine
    Source/Audio/SynthVoice.cpp
    Source/Audio/SynthSound.cpp
    Source/Audio/PatchEngine.cpp   # Story 21.4: one patch's engine (AD-16: one per layer)

    # DSP modules
    Source/DSP/Oscillator.cpp
    Source/DSP/AdsrEnvelope.cpp
    Source/DSP/BiquadFilter.cpp
    Source/DSP/Effects.cpp
)

juce_generate_juce_header(JASS)

# Embedded resources (Story 6.1): per-module online-help texts, now one Markdown file per
# module inside a per-language folder (Resources/<LANG>/<moduleId>.md), compiled into the
# binary so they are available in both Standalone and VST3 without any external file
# dependency. Markdown (instead of the old flat JSON) lets the texts carry formatting.
#
# One binary-data target PER LANGUAGE, each with its own NAMESPACE and HEADER_NAME. This is
# deliberate: juce_add_binary_data derives its C++ symbol from the file BASENAME only (path is
# dropped), so EN/osc1.md and DE/osc1.md would collide in a single target. Separate namespaces
# keep them apart, and distinct HEADER_NAMEs avoid two "BinaryData.h" headers clashing.
#
# CONFIGURE_DEPENDS re-globs at build time, so dropping in a new module .md is picked up on the
# next build. Adding a LANGUAGE = new Resources/<LANG> folder + a target below + one line in
# HelpTextStore (registerLanguage).
file(GLOB JASS_HELP_EN CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Resources/EN/*.md")
file(GLOB JASS_HELP_DE CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Resources/DE/*.md")
juce_add_binary_data(JASS_HelpEN HEADER_NAME HelpEN.h NAMESPACE HelpEN SOURCES ${JASS_HELP_EN})
juce_add_binary_data(JASS_HelpDE HEADER_NAME HelpDE.h NAMESPACE HelpDE SOURCES ${JASS_HELP_DE})

# Demo presets (shipped): embedded so the app can SEED them into the user's Presets folder on
# first run (see PresetIO::seedDemoPresets). Same one-target-with-own-namespace pattern as help.
file(GLOB JASS_DEMO_PRESETS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/DemoPresets/*.jass")
juce_add_binary_data(JASS_DemoPresets HEADER_NAME DemoPresets.h NAMESPACE DemoPresets SOURCES ${JASS_DEMO_PRESETS})

# Example wavetables (shipped): embedded so the app can SEED them into %AppData%\JASS\Wavetables
# on first run (PresetIO::seedWavetables); the LOAD WAV dialog opens there. Same pattern as above.
file(GLOB JASS_WAVETABLES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Wavetables/*.wav")
juce_add_binary_data(JASS_Wavetables HEADER_NAME Wavetables.h NAMESPACE Wavetables SOURCES ${JASS_WAVETABLES})

# Example SAMPLER recordings (Story 12.1): embedded and seeded into %AppData%\JASS\Samples on
# first run (PresetIO::seedSamples); the SAMPLER LOAD dialog opens there. Same pattern as above.
file(GLOB JASS_SAMPLES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Samples/*.wav"
                                         "${CMAKE_CURRENT_SOURCE_DIR}/Samples/*.sfz"
                                         "${CMAKE_CURRENT_SOURCE_DIR}/Samples/*.flac")
juce_add_binary_data(JASS_Samples HEADER_NAME Samples.h NAMESPACE Samples SOURCES ${JASS_SAMPLES})

# Factory controller profiles (Story 22.1 / 22.12): embedded and copied into %AppData%\JASS\Controllers
# when missing or unedited (ControllerProfiles::seedFactoryProfiles; what JASS wrote is recorded in the
# .factory sidecar there) — an edited file is never overwritten.
# Header/namespace "ControllerProfileFiles" so it cannot clash with Source/Audio/ControllerProfiles.h.
file(GLOB JASS_CONTROLLER_PROFILES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Controllers/*.json")
juce_add_binary_data(JASS_ControllerProfiles HEADER_NAME ControllerProfileFiles.h NAMESPACE ControllerProfileFiles
                     SOURCES ${JASS_CONTROLLER_PROFILES})

# Vectorisation baseline: AVX, not the compiler default.
#
# MSVC on x64 defaults to SSE2, which leaves most of the DSP scalar. MEASURED on the Kunstkopf
# 128-tap HRIR convolution (2026-08-10, tools-free microbenchmark, one panner, ns per sample):
#     SSE2  303.2      AVX  93.9      AVX2  93.9
# So AVX is worth 3.2x here — and AVX2 is worth NOTHING on top of it, because this code is
# multiply-accumulate over contiguous floats and gains nothing from AVX2's integer/gather work.
# Taking the lower of two equally fast settings costs nothing and keeps two more years of CPUs
# running: AVX is Sandy Bridge (2011) / Bulldozer (2011), AVX2 would demand Haswell (2013).
#
# This does raise the floor: a pre-2011 CPU will fault on an illegal instruction rather than run
# slowly. That is the trade being made deliberately, not a side effect.
if (MSVC)
    target_compile_options(JASS PUBLIC /arch:AVX)
else()
    target_compile_options(JASS PUBLIC -mavx)
endif()

target_compile_definitions(JASS PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    # VST3 has no MIDI CC events, so JUCE emulates them with 16 x 130 parameters ("MIDI CC 0|1" ...)
    # that Cubase lists in full: 2080 entries next to the rack modules (2026-10-10, maintainer in
    # Cubase: hundreds of MIDI entries). They stay off for that reason. Since Story 22.2 this has
    # a price: JASS reads pitch bend and the mod wheel (CC 1) from the MIDI buffer in
    # processBlock, and with the emulation off a DAW delivers neither — both work in the
    # standalone only (the help says so). Switching the flag on would switch them on in a DAW
    # with no further change. The controller profiles of Story 22.1 are standalone-only by their
    # own gate (isHostedByDaw), whatever this flag says.
    JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0
    _USE_MATH_DEFINES
)

target_link_libraries(JASS
    PRIVATE
        JASS_HelpEN
        JASS_HelpDE
        JASS_DemoPresets
        JASS_Wavetables
        JASS_Samples
        JASS_ControllerProfiles
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags
)

# Headless offline renderer for null tests (Story 21.4): a console exe on the same shared code as
# the Standalone and the VST3 — one preset in, one float WAV out (Source/Tools/RenderMain.cpp,
# driven by tools/rig/nulltest.py). Built the way JUCE builds its plug-in wrappers: the shared
# code target's include dirs re-exported privately, the shared code linked. Not shipped.
add_executable(JASS_Render Source/Tools/RenderMain.cpp)
target_include_directories(JASS_Render PRIVATE $<TARGET_PROPERTY:JASS,INCLUDE_DIRECTORIES>)
target_link_libraries(JASS_Render PRIVATE JASS)
# The selftest is a few very large functions: their frames outgrew the default 1 MB stack
# (0xC00000FD on entering controllerChecks, 2026-12-30). The tool only, not the instrument.
if(MSVC)
    target_link_options(JASS_Render PRIVATE /STACK:8388608)
endif()
