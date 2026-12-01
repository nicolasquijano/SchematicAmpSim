add_executable(sas_tests
  test_smoke.cpp
  test_linalg.cpp
  test_devices.cpp
  test_circuit.cpp
  test_oversample_cab.cpp
  test_preamp.cpp
  test_amp.cpp
  test_amp_blocks.cpp
  test_amp_builder.cpp
  test_amp_library.cpp
  test_amp_validate.cpp
  test_netlist.cpp
  test_embedded.cpp
  test_chain.cpp
  test_amps_generic.cpp
  test_split.cpp
  test_ir_align.cpp
  test_multi_ir.cpp
  test_tables.cpp
  test_gate.cpp
  test_condition.cpp
  test_speaker.cpp
  test_compressor.cpp
  test_twin_fx.cpp
  test_tuner.cpp
  test_stereo.cpp
  test_pitch.cpp
  test_eq.cpp
  test_delay_plate.cpp
  test_phaser.cpp
  test_chorus.cpp
  test_vibe.cpp
  test_tremolo_flanger.cpp
  test_ten_band_eq.cpp
  test_leslie_width.cpp
  test_spectrum.cpp
  test_version.cpp
  test_nam.cpp
  test_rack.cpp
  test_rack_modules.cpp)
target_compile_definitions(sas_tests PRIVATE
  SAS_GOLDEN_DIR="${CMAKE_SOURCE_DIR}/golden"
  SAS_AMPS_DIR="${CMAKE_SOURCE_DIR}/amps"
  SAS_TEST_DATA_DIR="${CMAKE_SOURCE_DIR}/tests/data"
  SAS_NAM_EXAMPLES_DIR="${nam_SOURCE_DIR}/example_models")
target_link_libraries(sas_tests PRIVATE sas_engine sas_amps Catch2::Catch2WithMain)

# Processor tests need the plugin's shared code (JUCE); kept as a separate executable so the
# engine tests stay JUCE-free.
add_executable(sas_plugin_tests plugin_tests.cpp)
target_include_directories(sas_plugin_tests PRIVATE ${CMAKE_SOURCE_DIR}/plugin)
target_link_libraries(sas_plugin_tests PRIVATE SchematicAmpSim sas_engine sas_amps juce::juce_audio_utils juce::juce_audio_formats
  juce::juce_dsp juce::juce_recommended_config_flags Catch2::Catch2WithMain)
target_compile_definitions(sas_plugin_tests PRIVATE SAS_GOLDEN_DIR="${CMAKE_SOURCE_DIR}/golden" JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 SAS_NAM_EXAMPLES_DIR="${nam_SOURCE_DIR}/example_models")

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(sas_tests ADD_TAGS_AS_LABELS)
catch_discover_tests(sas_plugin_tests TEST_PREFIX "plugin: " ADD_TAGS_AS_LABELS)
