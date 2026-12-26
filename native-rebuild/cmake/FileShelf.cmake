# 文件暂存架 (file shelf): pure staged-list logic, the edge glass window with
# OLE drag in/out, and its shell session.
include_guard(GLOBAL)
get_filename_component(_file_shelf_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

# Platform-independent model + persistence format; unit-tested on its own.
add_library(lume-file-shelf-model STATIC
  "${_file_shelf_root}/core/file_shelf/file_shelf_model.cpp")
target_include_directories(lume-file-shelf-model PUBLIC "${_file_shelf_root}")
target_compile_features(lume-file-shelf-model PUBLIC cxx_std_17)
lume_enable_native_warnings(lume-file-shelf-model)

add_library(lume-file-shelf STATIC
  "${_file_shelf_root}/platform/windows/file_shelf/file_shelf_window.cpp"
  "${_file_shelf_root}/apps/shell/file_shelf_session.cpp")
target_include_directories(lume-file-shelf PUBLIC "${_file_shelf_root}")
target_compile_features(lume-file-shelf PUBLIC cxx_std_17)
target_compile_definitions(lume-file-shelf PRIVATE
  UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
# lume-organizer-view supplies the shared bounded IDropTarget (CF_HDROP /
# Shell ID list); the drag source (CF_HDROP) lives in the shelf window.
target_link_libraries(lume-file-shelf PUBLIC lume-file-shelf-model
  PRIVATE lume-organizer-view user32 gdi32 shell32 ole32)
lume_enable_native_warnings(lume-file-shelf)

if(BUILD_TESTING)
  add_executable(lume-file-shelf-model-test
    "${_file_shelf_root}/tests/unit/file_shelf_model_test.cpp")
  target_link_libraries(lume-file-shelf-model-test PRIVATE lume-file-shelf-model)
  if(MINGW)
    target_link_options(lume-file-shelf-model-test PRIVATE -static)
  endif()
  lume_enable_native_warnings(lume-file-shelf-model-test)
  add_test(NAME lume-file-shelf-model-test COMMAND lume-file-shelf-model-test)
  set_tests_properties(lume-file-shelf-model-test PROPERTIES TIMEOUT 15 LABELS "isolated;file-shelf")
endif()
