# RmlUi 6.3 (https://github.com/mikke89/RmlUi, MIT - LICENSE.txt): its Core
# only, built static, for VoxHack's own menus (src/client/nhv_ui). No font
# engine of its own (the engine's fonts draw its text: nhv_ui's font
# interface), no Lua bindings, no debugger, no SVG or Lottie.
cmake_minimum_required(VERSION 3.12)
project(rmlui_core LANGUAGES CXX)

file(GLOB_RECURSE RMLUI_CORE_SRCS CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/Source/Core/*.cpp")

add_library(rmlui_core STATIC ${RMLUI_CORE_SRCS})
set_target_properties(rmlui_core PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
target_include_directories(rmlui_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Include")
target_compile_definitions(rmlui_core PUBLIC RMLUI_STATIC_LIB PRIVATE "RMLUI_VERSION=\"6.3\"")
if(NOT MSVC)
	# (its own code: not ours to tidy)
	target_compile_options(rmlui_core PRIVATE -w)
endif()
