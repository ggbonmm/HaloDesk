# 窗口分屏吸附 (window snap): pure zone/tiling/policy logic, the Win32 engine
# (WinEventHook drag tracking, preview overlay, Win+Alt+arrow hotkeys) and
# its shell session. Drag-snap yields while Windows' own arranging is on;
# see core/window_snap/window_snap_model.h.
include_guard(GLOBAL)
get_filename_component(_window_snap_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

# Platform-independent model; unit-tested on its own.
add_library(lume-window-snap-model STATIC
  "${_window_snap_root}/core/window_snap/window_snap_model.cpp")
target_include_directories(lume-window-snap-model PUBLIC "${_window_snap_root}")
target_compile_features(lume-window-snap-model PUBLIC cxx_std_17)
lume_enable_native_warnings(lume-window-snap-model)

add_library(lume-window-snap STATIC
  "${_window_snap_root}/platform/windows/window_snap/window_snap_engine.cpp"
  "${_window_snap_root}/apps/shell/window_snap_session.cpp")
target_include_directories(lume-window-snap PUBLIC "${_window_snap_root}")
target_compile_features(lume-window-snap PUBLIC cxx_std_17)
target_compile_definitions(lume-window-snap PRIVATE
  UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
# user32: WinEventHook/hotkeys/SetWindowPos; dwmapi: extended frame bounds
# and cloaked check; shcore: per-monitor DPI; advapi32: registry fallback
# for the system arranging state.
target_link_libraries(lume-window-snap PUBLIC lume-window-snap-model
  PRIVATE user32 gdi32 dwmapi shcore advapi32)
lume_enable_native_warnings(lume-window-snap)

if(BUILD_TESTING)
  add_executable(lume-window-snap-model-test
    "${_window_snap_root}/tests/unit/window_snap_model_test.cpp")
  target_link_libraries(lume-window-snap-model-test PRIVATE lume-window-snap-model)
  if(MINGW)
    target_link_options(lume-window-snap-model-test PRIVATE -static)
  endif()
  lume_enable_native_warnings(lume-window-snap-model-test)
  add_test(NAME lume-window-snap-model-test COMMAND lume-window-snap-model-test)
  set_tests_properties(lume-window-snap-model-test PROPERTIES TIMEOUT 15 LABELS "isolated;window-snap")
endif()
