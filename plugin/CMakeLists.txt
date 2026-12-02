# VST3 and a standalone application everywhere (no DAW needed), plus Audio Unit on macOS (Logic, GarageBand).
set(SAS_PLUGIN_FORMATS VST3 Standalone)
if(APPLE)
  list(APPEND SAS_PLUGIN_FORMATS AU)
endif()

# AAX (Pro Tools), only when you give the path to Avid's AAX SDK: cmake -DSAS_AAX_SDK_DIR=C:/path/to/AAX_SDK ...
# The SDK is not redistributable, so it is never fetched or copied into the repository. A build for a real Pro Tools
# also has to be signed with Avid's PACE tools (see docs/RELEASING.md).
set(SAS_AAX_SDK_DIR "" CACHE PATH "Path to Avid's AAX SDK (empty: no AAX build)")
if(SAS_AAX_SDK_DIR AND (WIN32 OR APPLE))
  if(NOT EXISTS "${SAS_AAX_SDK_DIR}/Interfaces/AAX.h")
    message(FATAL_ERROR "SAS_AAX_SDK_DIR=${SAS_AAX_SDK_DIR} does not look like the AAX SDK (Interfaces/AAX.h is missing)")
  endif()
  juce_set_aax_sdk_path("${SAS_AAX_SDK_DIR}")
  list(APPEND SAS_PLUGIN_FORMATS AAX)
endif()

juce_add_plugin(SchematicAmpSim
  VERSION ${PROJECT_VERSION}
  COMPANY_NAME "Nico"
  PLUGIN_MANUFACTURER_CODE Nico
  PLUGIN_CODE Sas1
  FORMATS ${SAS_PLUGIN_FORMATS}
  # Visible name (bundle file and name in the DAW). The VST3 class id comes from the manufacturer code
  # and PLUGIN_CODE above, not from this name.
  PRODUCT_NAME "Schematic Amp Sim"
  PLUGIN_NAME "Schematic Amp Sim"
  IS_SYNTH FALSE
  NEEDS_MIDI_INPUT FALSE
  NEEDS_MIDI_OUTPUT FALSE
  COPY_PLUGIN_AFTER_BUILD FALSE
  VST3_CATEGORIES Fx Distortion
  AU_MAIN_TYPE kAudioUnitType_Effect
  BUNDLE_ID com.nicolasquijano.schematicampsim
  # The application icon (the standalone: the window, the taskbar and the .exe); drawn in plugin/icon/icon.vectorcraft.
  ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/icon/icon-256.png"
  ICON_SMALL "${CMAKE_CURRENT_SOURCE_DIR}/icon/icon-64.png")

target_sources(SchematicAmpSim PRIVATE
  PluginProcessor.cpp
  ProcessorParams.cpp
  ProcessorRack.cpp
  ProcessorIrNam.cpp
  ProcessorMulti.cpp
  MultiPanel.cpp
  ProcessorState.cpp
  UserAmps.cpp
  UserAmps.h
  ProcessorCommon.h
  PluginProcessor.h
  AmpFace.cpp
  AmpFace.h
  PluginEditor.cpp
  CircuitPage.cpp
  BuilderPage.cpp
  BuilderPage.h
  UserAmpLibraryUi.cpp
  UserAmpLibraryUi.h
  EditorWidgets.cpp
  EqCurve.cpp
  PluginEditor.h
  CabinetModule.h
  I18n.cpp
  I18n.h
  I18nEs.cpp
  I18nPt.cpp
  I18nIt.cpp
  I18nZh.cpp
  I18nFr.cpp
  I18nDe.cpp
  I18nJa.cpp
  I18nRu.cpp
  I18nKo.cpp
  ModuleUnit.cpp
  ModuleUnit.h
  ParallelPanels.cpp
  ParallelPanels.h
  RackPage.cpp
  RackPage.h
  RackState.cpp
  RackState.h)

target_compile_definitions(SchematicAmpSim PUBLIC
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0
  JUCE_VST3_CAN_REPLACE_VST2=0
  JUCE_DISPLAY_SPLASH_SCREEN=0)

if(SAS_ASIO_SDK_DIR)
  target_include_directories(SchematicAmpSim PRIVATE "${SAS_ASIO_SDK_DIR}")
  target_compile_definitions(SchematicAmpSim PUBLIC JUCE_ASIO=1)
endif()

# The amps' own fronts: amps/<id>/face/*.png, renamed <id>_<name>.png so the binary-data names do not collide.
file(GLOB _face_pngs CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/amps/*/face/*.png")
set(_face_copies "")
foreach(_png IN LISTS _face_pngs)
  get_filename_component(_name "${_png}" NAME)
  get_filename_component(_facedir "${_png}" DIRECTORY)
  get_filename_component(_ampdir "${_facedir}" DIRECTORY)
  get_filename_component(_id "${_ampdir}" NAME)
  # Only amps whose amp.json asks for a faceplate carry their images; the others keep theirs in the repo for later.
  file(READ "${_ampdir}/amp.json" _ampjson)
  string(FIND "${_ampjson}" "\"faceplate\"" _wants_face)
  if(_wants_face EQUAL -1)
    continue()
  endif()
  configure_file("${_png}" "${CMAKE_BINARY_DIR}/faces/${_id}_${_name}" COPYONLY)
  list(APPEND _face_copies "${CMAKE_BINARY_DIR}/faces/${_id}_${_name}")
endforeach()
# The circuit page's drawings: amps/<id>/face/circuit.svg (the preamp) and circuit_power.svg (the power amp), drawn in VectorCraft (the wires, tubes and pots carry ids that the page colours).
file(GLOB _circuit_svgs CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/amps/*/face/circuit*.svg")
foreach(_svg IN LISTS _circuit_svgs)
  get_filename_component(_name "${_svg}" NAME)
  get_filename_component(_facedir "${_svg}" DIRECTORY)
  get_filename_component(_ampdir "${_facedir}" DIRECTORY)
  get_filename_component(_id "${_ampdir}" NAME)
  configure_file("${_svg}" "${CMAKE_BINARY_DIR}/faces/${_id}_${_name}" COPYONLY)
  list(APPEND _face_copies "${CMAKE_BINARY_DIR}/faces/${_id}_${_name}")
endforeach()
if(_face_copies)
  juce_add_binary_data(SasFaces SOURCES ${_face_copies})
  set_target_properties(SasFaces PROPERTIES POSITION_INDEPENDENT_CODE ON)
  target_compile_definitions(SchematicAmpSim PRIVATE SAS_HAS_FACES=1)
endif()

# Cabinet impulse responses built into the plugin: plugin/cabs/*.wav (listed in the cabinet page, see SasProcessor::builtInImpulseResponse*).
# The WAV files are NOT part of the repository (they are third-party, see plugin/cabs/README.md): a build that finds none still works,
# with an empty list, through a stub header with the same names.
file(GLOB _cab_wavs CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/cabs/*.wav")
list(SORT _cab_wavs)
if(_cab_wavs)
  juce_add_binary_data(SasCabs HEADER_NAME CabData.h NAMESPACE CabData SOURCES ${_cab_wavs})
  set_target_properties(SasCabs PROPERTIES POSITION_INDEPENDENT_CODE ON)
else()
  message(STATUS "SchematicAmpSim: no cabinet impulses in plugin/cabs (the built-in list will be empty)")
  file(WRITE "${CMAKE_BINARY_DIR}/cab_stub/CabData.h" "#pragma once
// Generated: no impulse responses were found in plugin/cabs, so there are none built in.
namespace CabData {
constexpr int namedResourceListSize = 0;
inline const char* namedResourceList[1] = {\"\"};
inline const char* originalFilenames[1] = {\"\"};
inline const char* getNamedResource(const char*, int& size) { size = 0; return nullptr; }
}  // namespace CabData
")
  target_include_directories(SchematicAmpSim PRIVATE "${CMAKE_BINARY_DIR}/cab_stub")
endif()

# The product icon, drawn at the top of the editor (the same artwork as the application icon).
juce_add_binary_data(SasIcon HEADER_NAME IconData.h NAMESPACE IconData SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/icon/icon-256.png")
set_target_properties(SasIcon PROPERTIES POSITION_INDEPENDENT_CODE ON)

# The power tubes of the amp page (plugin/tubes/tube.vectorcraft): four layers of the same size, drawn one over the other with the glow in between.
# And the power transistor (plugin/tubes/transistor.vectorcraft) that stands for them in the amps with a transistor output stage.
juce_add_binary_data(SasTubes HEADER_NAME TubeData.h NAMESPACE TubeData SOURCES
  "${CMAKE_CURRENT_SOURCE_DIR}/tubes/tube_back.png"
  "${CMAKE_CURRENT_SOURCE_DIR}/tubes/tube_heater.png"
  "${CMAKE_CURRENT_SOURCE_DIR}/tubes/tube_plate.png"
  "${CMAKE_CURRENT_SOURCE_DIR}/tubes/tube_front.png"
  "${CMAKE_CURRENT_SOURCE_DIR}/tubes/transistor.png")
set_target_properties(SasTubes PROPERTIES POSITION_INDEPENDENT_CODE ON)

target_link_libraries(SchematicAmpSim
  PRIVATE
    SasIcon
    SasTubes
    $<$<BOOL:${_cab_wavs}>:SasCabs>
    sas_engine
    sas_amps
    $<$<BOOL:${_face_copies}>:SasFaces>
    juce::juce_audio_utils
    juce::juce_dsp
  PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)

# The Spanish texts are written as UTF-8 in the source.
if(MSVC)
  set_source_files_properties(I18nEs.cpp I18nPt.cpp I18nIt.cpp I18nZh.cpp I18nFr.cpp I18nDe.cpp I18nJa.cpp I18nRu.cpp I18nKo.cpp PROPERTIES COMPILE_OPTIONS /utf-8)
endif()
