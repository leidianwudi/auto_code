if(NOT AC_BUILD_GAME_TESTS)
  return()
endif()
if(NOT WIN32)
  message(FATAL_ERROR "game_automation currently requires Windows x64")
endif()

option(GAME_WITH_VISION "Enable OpenCV and ONNX Runtime DirectML" OFF)
set(GAME_ORT_ROOT "" CACHE PATH "Extracted Microsoft.ML.OnnxRuntime.DirectML package")
set(GAME_DIRECTML_ROOT "" CACHE PATH "Extracted Microsoft.AI.DirectML package")

add_library(game_authoring STATIC authoring/flow_compiler.cpp authoring/visual_assets.cpp authoring/package_inputs.cpp)
target_link_libraries(game_authoring PUBLIC Qt6::Core ac_engine)
target_include_directories(game_authoring PUBLIC "${PROJECT_SOURCE_DIR}")
target_compile_features(game_authoring PUBLIC cxx_std_20)
target_compile_options(game_authoring PRIVATE /utf-8)

add_library(game_framework STATIC
  devices/ldplayer_provider.cpp runner/device_session.cpp runner/flow_debugger.cpp
  runner/console_output.cpp runner/probe_session.cpp runner/case_package.cpp runner/result_writer.cpp runner/case_executor.cpp
  runner/execution_control.cpp runner/target_recovery.cpp runner/group_supervisor.cpp runner/task_identity.cpp runner/run_support.cpp runner/worker_supervisor.cpp runner/multi_runner.cpp capability/api_contract.cpp capability/game_api.cpp capability/game_context.cpp
  capability/util/process_metrics.cpp capability/util/command_runner.cpp
  capability/screen/image_codec.cpp capability/screen/window_target.cpp
  capability/screen/capture_backend.cpp capability/screen/dxgi_capture.cpp
  capability/screen/wgc_capture.cpp capability/screen/adb_capture.cpp
  capability/screen/vm_capture.cpp capability/vm/vm_config.cpp
  capability/input/input_backend.cpp capability/input/send_input.cpp
  capability/input/adb_input.cpp capability/input/vm_input.cpp
)
target_link_libraries(game_framework PUBLIC ac_engine game_authoring PRIVATE d3d11 dxgi user32 ole32
  windowscodecs psapi dwmapi windowsapp)
target_compile_features(game_framework PUBLIC cxx_std_20)
target_compile_definitions(game_framework PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
target_include_directories(game_framework PUBLIC "${PROJECT_SOURCE_DIR}")
if(MSVC)
  target_compile_options(game_framework PRIVATE /utf-8 /W4)
endif()

add_executable(game_runner runner/main.cpp)
target_link_libraries(game_runner PRIVATE game_framework)
target_compile_options(game_runner PRIVATE /utf-8)
set_target_properties(game_runner PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>")

if(GAME_WITH_VISION)
  find_package(OpenCV 4 REQUIRED COMPONENTS core imgproc imgcodecs)
  target_include_directories(game_framework PRIVATE ${OpenCV_INCLUDE_DIRS}
    "${GAME_ORT_ROOT}/build/native/include" "${GAME_DIRECTML_ROOT}/include")
  target_link_libraries(game_framework PRIVATE ${OpenCV_LIBS})
  target_compile_definitions(game_framework PUBLIC GAME_WITH_VISION=1)
  target_sources(game_framework PRIVATE capability/detect/detector_onnx.cpp capability/detect/detector_pool.cpp)
endif()

# 只部署 Core/Network；runner 不使用 Qt 平台插件或数据库运行时。
add_custom_command(TARGET game_runner POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:game_runner>/file"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PROJECT_SOURCE_DIR}/file/builtin.d.ac"
    "$<TARGET_FILE_DIR:game_runner>/file"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "$<TARGET_FILE:Qt6::Core>" "$<TARGET_FILE:Qt6::Network>" "$<TARGET_FILE_DIR:game_runner>")
if(GAME_WITH_VISION)
  add_custom_command(TARGET game_runner POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${GAME_ORT_ROOT}/runtimes/win-x64/native/onnxruntime.dll"
      "${GAME_ORT_ROOT}/runtimes/win-x64/native/onnxruntime_providers_shared.dll"
      "${GAME_DIRECTML_ROOT}/bin/x64-win/DirectML.dll"
      "$<TARGET_FILE_DIR:game_runner>")
endif()

# 专用交互桌面测试夹具不进入产品分发，默认构建也不弹出窗口。
add_executable(game_backend_fixture EXCLUDE_FROM_ALL tests/backend_fixture.cpp)
target_link_libraries(game_backend_fixture PRIVATE game_framework)
target_compile_options(game_backend_fixture PRIVATE /utf-8)
set_target_properties(game_backend_fixture PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>")

add_executable(game_desktop_fixture EXCLUDE_FROM_ALL tests/desktop_fixture.cpp)
target_link_libraries(game_desktop_fixture PRIVATE Qt6::Core user32 gdi32)
target_compile_options(game_desktop_fixture PRIVATE /utf-8)
set_target_properties(game_desktop_fixture PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>")

# 纯函数回归（客户区裁剪、退出码聚合），无窗口、无桌面依赖。
add_executable(game_framework_tests EXCLUDE_FROM_ALL tests/test_framework.cpp)
target_link_libraries(game_framework_tests PRIVATE game_framework)
add_dependencies(game_framework_tests game_backend_fixture)
target_compile_options(game_framework_tests PRIVATE /utf-8)
set_target_properties(game_framework_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>")

if(AC_BUILD_IDE)
  add_library(ac_ui_game STATIC ui/device_client.cpp ui/device_client.h ui/device_canvas.h
    ui/preparation_session.h ui/evidence_loader.h ui/workspace_directory.h
    ui/flow_value_editor.cpp ui/flow_value_editor.h ui/parameter_dialog.cpp ui/parameter_dialog.h ui/device_workspace_settings.cpp ui/device_workspace_settings.h ui/flow_draft_store.cpp ui/flow_draft_store.h ui/flow_editor.cpp ui/flow_editor.h ui/visual_workspace.cpp ui/visual_workspace.h
    ui/annotation_draft.cpp ui/annotation_session.cpp
    ui/annotation_session.h ui/game_dev_ui.cpp ui/game_dev_ui.h ui/image_annotator.h
    ui/workspace_switch.cpp)
  target_link_libraries(ac_ui_game PUBLIC ac_ui game_authoring PRIVATE Qt6::Concurrent)
  target_compile_features(ac_ui_game PUBLIC cxx_std_20)
  target_compile_options(ac_ui_game PRIVATE /utf-8)
  add_executable(game_visual_ui_tests EXCLUDE_FROM_ALL tests/test_visual_ui.cpp)
  target_link_libraries(game_visual_ui_tests PRIVATE ac_ui_game Qt6::Concurrent)
  target_compile_options(game_visual_ui_tests PRIVATE /utf-8)
  add_dependencies(game_visual_ui_tests auto_code game_backend_fixture game_runner)
  add_custom_command(TARGET game_visual_ui_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:game_visual_ui_tests>/platforms"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "$<IF:$<CONFIG:Debug>,${Qt6_DIR}/../../../plugins/platforms/qoffscreend.dll,${Qt6_DIR}/../../../plugins/platforms/qoffscreen.dll>"
      "$<TARGET_FILE_DIR:game_visual_ui_tests>/platforms")
  set_target_properties(game_visual_ui_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>")
  add_executable(game_ui_tests EXCLUDE_FROM_ALL tests/test_ui.cpp)
  target_link_libraries(game_ui_tests PRIVATE ac_ui_game)
  target_compile_options(game_ui_tests PRIVATE /utf-8)
  add_dependencies(game_ui_tests auto_code)
  set_target_properties(game_ui_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>")
endif()

# ── CTest 一键回归（需先构建对应测试目标；UI 用 offscreen 平台避免弹窗）──
add_test(NAME game_framework_tests COMMAND game_framework_tests)
if(AC_BUILD_IDE)
  add_test(NAME game_visual_ui_tests COMMAND game_visual_ui_tests "$<TARGET_FILE:game_runner>" "$<TARGET_FILE:game_backend_fixture>")
  set_tests_properties(game_visual_ui_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
  add_test(NAME game_ui_tests COMMAND game_ui_tests)
  set_tests_properties(game_ui_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
# runner 协议回归（Python）：找不到解释器时静默跳过
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
  set(gameProtocolFlags)
  if(GAME_WITH_VISION)
    list(APPEND gameProtocolFlags --vision)
  endif()
  add_test(NAME game_visual_runner_protocol
    COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_visual_runner.py"
            --runner "$<TARGET_FILE:game_runner>" --backend-fixture "$<TARGET_FILE:game_backend_fixture>" ${gameProtocolFlags})
  add_test(NAME game_runner_protocol
    COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_runner.py"
            --runner "$<TARGET_FILE:game_runner>" --backend-fixture "$<TARGET_FILE:game_backend_fixture>" ${gameProtocolFlags})
endif()
