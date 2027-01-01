cmake_minimum_required(VERSION 3.21)

project(Snapshot VERSION 21.0.0 LANGUAGES CXX RC)

if("${PROJECT_SOURCE_DIR}" STREQUAL "${PROJECT_BINARY_DIR}")
	message(FATAL_ERROR "in-source builds are not allowed")
endif()

if(DEFINED ENV{CommonLibSSEPath_NG} AND IS_DIRECTORY "$ENV{CommonLibSSEPath_NG}")
	set(COMMONLIB_DIR "$ENV{CommonLibSSEPath_NG}")
else()
	set(COMMONLIB_DIR "C:/dllmaker/CommonLibSSE-NG")
endif()
message(STATUS "Using CommonLibSSE-NG from: ${COMMONLIB_DIR}")

set(ENABLE_SKYRIM_SE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_AE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_VR OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(SKSE_SUPPORT_PATCH_SAFETY OFF CACHE BOOL "" FORCE)

add_subdirectory("${COMMONLIB_DIR}" CommonLibSSE EXCLUDE_FROM_ALL)

add_library(${PROJECT_NAME} SHARED
	src/Main.cpp
	src/Journal.cpp
	src/Journal.h
	src/GhostWatch.cpp
	src/GhostWatch.h
	src/CombatWatch.cpp
	src/CombatWatch.h
	src/Html.cpp
	src/Html.h
	src/Live.cpp
	src/Live.h
	src/Undone.cpp
	src/Sound.cpp
	src/Sound.h
	src/Scene.cpp
	src/SceneLive.cpp
	src/SceneLive.h
	src/Ground.cpp
	src/Ground.h
	src/GroundMath.h
	src/PictureMath.h
	src/Pictures.cpp
	src/Pictures.h
	src/Undone.h
	src/SessionLog.cpp
	src/SessionLog.h
	src/SleepTiming.cpp
	src/SleepTiming.h
	src/PCH.h
)

target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_23)

target_include_directories(${PROJECT_NAME}
	PRIVATE
		"${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_compile_definitions(${PROJECT_NAME}
	PRIVATE
		UNICODE
		_UNICODE
		NOMINMAX
		WIN32_LEAN_AND_MEAN
)

target_compile_options(${PROJECT_NAME}
	PRIVATE
		/permissive-
		/Zc:preprocessor
		/EHsc
		/utf-8
		/MP
		$<$<CONFIG:Release>:/Zi>
)

target_link_options(${PROJECT_NAME}
	PRIVATE
		$<$<CONFIG:Release>:/DEBUG:FULL /OPT:REF /OPT:ICF /INCREMENTAL:NO>
)

target_precompile_headers(${PROJECT_NAME} PRIVATE src/PCH.h)

target_link_libraries(${PROJECT_NAME} PRIVATE CommonLibSSE::CommonLibSSE shell32 ole32 ws2_32 d3d11 dxgi windowscodecs)

# No automatic copy: the finished DLL and PDB stay in build\Release\

# ---------------------------------------------------------------- SnapshotLive.exe (Snapshot 5)
# The live window for a second monitor (or an iPad). Plain Win32 + Winsock, no CommonLib. Serves app/ui.html (built in
# as a resource) on port 8766 and passes /api/* on to Snapshot.dll inside the game (127.0.0.1:8765).
add_executable(SnapshotLive WIN32
	app/SnapshotLive.cpp
	app/SnapshotLive.rc
)
target_compile_features(SnapshotLive PRIVATE cxx_std_23)
target_compile_definitions(SnapshotLive PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(SnapshotLive PRIVATE /permissive- /EHsc /utf-8)
set_target_properties(SnapshotLive PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded")  # no VC++ runtime needed
target_link_libraries(SnapshotLive PRIVATE ws2_32 shell32 iphlpapi advapi32)
