cmake_minimum_required(VERSION 3.14)

if(NOT DEFINED ENV{VITASDK} AND NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  message(FATAL_ERROR "Please define VITASDK env var to point to your SDK path or set CMAKE_TOOLCHAIN_FILE.")
endif()

if(DEFINED ENV{VITASDK} AND "$ENV{VITASDK}" MATCHES "[Hh]ardfp")
  message(
    FATAL_ERROR
      "BOZ is a softfp binary. Use VitaSDK-softfp, not a hardfp SDK. Recommended: use Docker image atamanenko/vitasdk-softfp:latest@sha256:f4aa31a9af479e35beda649f0c21f9dfcd0cf8a43de1d63f5041da25e94173f7"
  )
endif()

set(CMAKE_TOOLCHAIN_FILE
    "$ENV{VITASDK}/share/vita.toolchain.cmake"
    CACHE PATH "Toolchain file")

project(boz_vita C CXX)

include("${VITASDK}/share/vita.cmake" REQUIRED)

set(VITA_APP_NAME "BOZ")
set(VITA_TITLEID "BOZ000001")
set(VITA_VPKNAME "boz_vita")
set(VITA_VERSION "02.03")
set(VITA_MKSFOEX_FLAGS "-d ATTRIBUTE2=12")

set(PSVITAIP
    ""
    CACHE STRING "PS Vita IP address for deployment targets")
set(PARSECOREPATH
    "$ENV{PARSECOREPATH}"
    CACHE STRING "vita-parse-core main.py")

# Game-specific definitions
set(DATA_PATH
    "ux0:data/boz/"
    CACHE STRING "Path to BOZ data (with trailing /)")
set(BOZ_S3E_PATH
    "${DATA_PATH}boz.s3e"
    CACHE STRING "Path to compressed BOZ Marmalade image")
set(BOZ_S3E_DEC_PATH
    "${DATA_PATH}boz.s3e.dec"
    CACHE STRING "Path to decompressed BOZ Marmalade image")
add_definitions(-DDATA_PATH="${DATA_PATH}" -DBOZ_S3E_PATH="${BOZ_S3E_PATH}" -DBOZ_S3E_DEC_PATH="${BOZ_S3E_DEC_PATH}")

add_definitions(-D_GNU_SOURCE -D__POSIX_VISIBLE=999999)

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wl,-q -mfloat-abi=softfp -std=gnu11 -Wno-deprecated")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wl,-q -mfloat-abi=softfp -std=gnu++20 -Wno-write-strings -Wno-psabi")
# boz_vertex_program_cache.c answers vitaGL's per-draw vertex program lookups and
# corrects vertex arrays that vitaGL mistakes for interleaved ones.
set(CMAKE_EXE_LINKER_FLAGS
    "${CMAKE_EXE_LINKER_FLAGS} -Wl,--wrap=sceGxmShaderPatcherCreateVertexProgram -Wl,--wrap=sceGxmShaderPatcherForceUnregisterProgram -Wl,--wrap=sceGxmSetVertexStream")

if(NOT CMAKE_C_FLAGS MATCHES "-mfloat-abi=softfp" OR NOT CMAKE_CXX_FLAGS MATCHES "-mfloat-abi=softfp")
  message(FATAL_ERROR "BOZ must be built with -mfloat-abi=softfp.")
endif()

if(CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -O1 -g3")
  set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -O1 -g3")
else()
  set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -O3 -g0 -ffast-math")
  set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -O3 -g0 -ffast-math")
endif()

set(BOZ_AUDIO_LGPL_LIBS sndfile mpg123)

set(BOZ_AUDIO_NON_LGPL_LIBS opus vorbis ogg vorbisenc vorbisfile FLAC)

if(EXISTS "$ENV{VITASDK}/arm-vita-eabi/lib/libmp3lame.a")
  set(BOZ_AUDIO_MP3LAME_LIB mp3lame)
else()
  message(WARNING "libmp3lame.a was not found in this VitaSDK; skipping optional mp3lame link dependency.")
endif()

set(BOZ_AUDIO_CODEC_LIBS ${BOZ_AUDIO_LGPL_LIBS} ${BOZ_AUDIO_NON_LGPL_LIBS} ${BOZ_AUDIO_MP3LAME_LIB})

set(BOZ_VITAGL_DIR "${CMAKE_SOURCE_DIR}/vitagl")
set(BOZ_VITAGL_ARCHIVE "${BOZ_VITAGL_DIR}/libvitaGL.a")
set(BOZ_VITAGL_FLAGS
    NO_DEBUG=1
    SOFTFP_ABI=1
    NO_SPLASHSCREEN=1
    HAVE_SHADER_CACHE=1
    USE_SCRATCH_MEMORY=1
    DEPTH_STENCIL_HACK=1)

if(NOT EXISTS "${BOZ_VITAGL_DIR}/Makefile")
  message(FATAL_ERROR "VitaGL is missing. Run: git submodule update --init --recursive")
endif()

add_custom_target(
  boz_vitagl
  COMMAND ${CMAKE_COMMAND} -E env ${BOZ_VITAGL_FLAGS} ${CMAKE_MAKE_PROGRAM} -C "${BOZ_VITAGL_DIR}"
  BYPRODUCTS "${BOZ_VITAGL_ARCHIVE}"
  WORKING_DIRECTORY "${BOZ_VITAGL_DIR}"
  COMMENT "Building VitaGL"
  VERBATIM)

set(MARMALADE_SOURCES source/marmalade/s3e_compat.c source/marmalade/xe3u_loader.c source/marmalade/lzma/LzmaDec.c)

set(BOZ_GAME_SOURCES
    source/main.c
    source/boz/apk_assets.c
    source/boz/boz_camera_config.c
    source/boz/boz_camera_interpolation.c
    source/boz/boz_dead_ops_perf.c
    source/boz/boz_material_animation_smoothing.c
    source/boz/boz_cheats.c
    source/boz/boz_console_codec.c
    source/boz/boz_console_config.c
    source/boz/boz_config_patches.c
    source/boz/boz_cotd_cast.c
    source/boz/boz_gamma_config.c
    source/boz/boz_game_patches.c
    source/boz/boz_gl.c
    source/boz/boz_imports.c
    source/boz/boz_livearea.cpp
    source/boz/boz_menu_smoothing.c
    source/boz/boz_msaa_config.c
    source/boz/boz_multiplayer_crossplay.c
    source/boz/boz_multiplayer_lobby.c
    source/boz/boz_resource_overlay.c
    source/boz/boz_run_animation_fix.c
    source/boz/boz_runtime.c
    source/boz/boz_s3e_host.c
    source/boz/boz_tweaks_guard.c
    source/boz/boz_zombie_limits.c
    source/boz/boz_vertex_program_cache.c
    source/boz/pvrt-dec.cpp
    source/boz/native_symbols.c
    source/reimpl/egl.c
    source/utils/dialog.c
    source/utils/glutil.c
    source/utils/utils.c
    lib/sha1/sha1.c)

option(BOZ_DEAD_OPS_PROFILE "Log per-class frame time and object counts to dead_ops_profile_NN.csv" OFF)
if(BOZ_DEAD_OPS_PROFILE)
  list(APPEND BOZ_GAME_SOURCES source/boz/boz_dead_ops_profile.c)
  add_definitions(-DBOZ_DEAD_OPS_PROFILE)
endif()

option(BOZ_MULTIPLAYER_TRACE "Record online joins and peer packets to multiplayer_trace.txt" OFF)
if(BOZ_MULTIPLAYER_TRACE)
  list(APPEND BOZ_GAME_SOURCES source/boz/boz_multiplayer_trace.c)
  add_definitions(-DBOZ_MULTIPLAYER_TRACE)
endif()

set(BOZ_APP_SOURCES ${MARMALADE_SOURCES} ${BOZ_GAME_SOURCES})

add_library(boz_vita_objects OBJECT ${BOZ_APP_SOURCES})
add_executable(${CMAKE_PROJECT_NAME} $<TARGET_OBJECTS:boz_vita_objects>)

set(BOZ_LIVEAREA_BGAPP_STUB_DIR "${CMAKE_BINARY_DIR}/livearea-bgapp-stubs")
set(BOZ_LIVEAREA_BGAPP_STUB "${BOZ_LIVEAREA_BGAPP_STUB_DIR}/libSceLiveAreaUtil_stub.a")
add_custom_command(
  OUTPUT ${BOZ_LIVEAREA_BGAPP_STUB}
  COMMAND ${CMAKE_COMMAND} -E make_directory ${BOZ_LIVEAREA_BGAPP_STUB_DIR}
  COMMAND ${VITA_LIBS_GEN} ${CMAKE_SOURCE_DIR}/cmake/SceLiveAreaUtilBgApp.yml ${BOZ_LIVEAREA_BGAPP_STUB_DIR}
  COMMAND ${CMAKE_MAKE_PROGRAM} -C ${BOZ_LIVEAREA_BGAPP_STUB_DIR} libSceLiveAreaUtil_stub.a
  DEPENDS ${CMAKE_SOURCE_DIR}/cmake/SceLiveAreaUtilBgApp.yml
  VERBATIM)
add_custom_target(boz_livearea_bgapp_stub DEPENDS ${BOZ_LIVEAREA_BGAPP_STUB})
add_dependencies(${CMAKE_PROJECT_NAME} boz_livearea_bgapp_stub)

target_compile_definitions(boz_vita_objects PUBLIC BOZ_TITLE_ID="${VITA_TITLEID}")

set_target_properties(${CMAKE_PROJECT_NAME} PROPERTIES LINKER_LANGUAGE CXX)

add_dependencies(${CMAKE_PROJECT_NAME} boz_vitagl)

target_include_directories(boz_vita_objects SYSTEM PUBLIC ${CMAKE_SOURCE_DIR}/lib)

target_include_directories(boz_vita_objects PUBLIC ${CMAKE_SOURCE_DIR}/source)

target_include_directories(boz_vita_objects SYSTEM BEFORE PUBLIC ${BOZ_VITAGL_DIR}/source)

target_link_libraries(
  ${CMAKE_PROJECT_NAME}
  -Wl,--whole-archive
  pthread
  -Wl,--no-whole-archive
  ${BOZ_AUDIO_CODEC_LIBS}
  ${BOZ_VITAGL_ARCHIVE}
  vitashark
  SceShaccCgExt
  stdc++
  taihen_stub
  SceShaccCg_stub
  z
  m
  ScePgf_stub
  mathneon
  kubridge_stub
  SceHid_stub
  SceNet_stub
  SceNetCtl_stub
  SceSysmodule_stub
  SceTouch_stub
  SceMotion_stub
  SceAppMgr_stub
  SceAppUtil_stub
  SceAudio_stub
  SceAudioIn_stub
  SceCommonDialog_stub
  SceDisplay_stub
  SceKernelDmacMgr_stub
  SceCtrl_stub
  SceGxm_stub
  ScePower_stub
  SceTouch_stub
  SceLiveArea_stub
  ${BOZ_LIVEAREA_BGAPP_STUB}
  SceVshBridge_stub)

vita_create_self(eboot.bin ${CMAKE_PROJECT_NAME} UNSAFE NOASLR)
vita_create_vpk(
  ${VITA_VPKNAME}.vpk
  ${VITA_TITLEID}
  eboot.bin
  VERSION
  ${VITA_VERSION}
  NAME
  ${VITA_APP_NAME}
  FILE
  ${CMAKE_SOURCE_DIR}/extras/cpuinfo
  cpuinfo
  ${CMAKE_SOURCE_DIR}/extras/meminfo
  meminfo
  ${CMAKE_SOURCE_DIR}/extras/urandom
  urandom
  ${CMAKE_SOURCE_DIR}/extras/livearea/icon0.png
  sce_sys/icon0.png
  ${CMAKE_SOURCE_DIR}/extras/livearea/pic0.png
  sce_sys/pic0.png
  ${CMAKE_SOURCE_DIR}/extras/livearea/startup.png
  sce_sys/livearea/contents/startup.png
  ${CMAKE_SOURCE_DIR}/extras/livearea/bg0.png
  sce_sys/livearea/contents/bg0.png
  ${CMAKE_SOURCE_DIR}/extras/livearea/template.xml
  sce_sys/livearea/contents/template.xml)

find_package(Git REQUIRED)

set(BOZ_SOFTFP_DOCKER_IMAGE
    "boz-vitasdk-softfp-org-pyelftools032:latest"
    CACHE STRING "Softfp build image")
set(BOZ_LGPL_KIT_NAME "${VITA_VPKNAME}-lgpl-relink-kit")
set(BOZ_DIST_DIR "${CMAKE_BINARY_DIR}/dist")
set(BOZ_LGPL_WORK_DIR "${CMAKE_BINARY_DIR}/lgpl-relink")
set(BOZ_LGPL_KIT_ROOT "${CMAKE_BINARY_DIR}/${BOZ_LGPL_KIT_NAME}")
set(BOZ_LGPL_APP_OBJECT "${BOZ_LGPL_WORK_DIR}/boz_vita-app.o")
set(BOZ_VITAGL_SOURCE_ZIP "${BOZ_LGPL_WORK_DIR}/vitagl-source.zip")
set(BOZ_LGPL_RELINK_ZIP "${BOZ_DIST_DIR}/${BOZ_LGPL_KIT_NAME}.zip")
set(BOZ_STANDALONE_VPK "${BOZ_DIST_DIR}/${VITA_VPKNAME}.vpk")

function(boz_cmake_list_literal out)
  set(result)
  foreach(item IN LISTS ARGN)
    string(APPEND result "\"${item}\" ")
  endforeach()
  set(${out}
      "${result}"
      PARENT_SCOPE)
endfunction()

string(TOUPPER "${CMAKE_BUILD_TYPE}" BOZ_BUILD_TYPE_UPPER)
set(BOZ_RELINK_LINK_FLAGS
    "${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${BOZ_BUILD_TYPE_UPPER}} ${CMAKE_EXE_LINKER_FLAGS} ${CMAKE_EXE_LINKER_FLAGS_${BOZ_BUILD_TYPE_UPPER}}")
separate_arguments(BOZ_RELINK_LINK_FLAGS_LIST UNIX_COMMAND "${BOZ_RELINK_LINK_FLAGS}")
boz_cmake_list_literal(BOZ_RELINK_LINK_FLAGS_CMAKE ${BOZ_RELINK_LINK_FLAGS_LIST})
boz_cmake_list_literal(BOZ_VITAGL_FLAGS_CMAKE ${BOZ_VITAGL_FLAGS})
string(REPLACE ";" " " BOZ_VITAGL_FLAGS_TEXT "${BOZ_VITAGL_FLAGS}")

execute_process(
  COMMAND ${GIT_EXECUTABLE} -C "${BOZ_VITAGL_DIR}" rev-parse HEAD
  OUTPUT_VARIABLE BOZ_VITAGL_HEAD
  OUTPUT_STRIP_TRAILING_WHITESPACE)
execute_process(
  COMMAND ${GIT_EXECUTABLE} -C "${BOZ_VITAGL_DIR}" status --porcelain
  OUTPUT_VARIABLE BOZ_VITAGL_STATUS
  OUTPUT_STRIP_TRAILING_WHITESPACE)
execute_process(
  COMMAND ${GIT_EXECUTABLE} -C "${BOZ_VITAGL_DIR}" remote get-url origin
  OUTPUT_VARIABLE BOZ_VITAGL_REMOTE
  OUTPUT_STRIP_TRAILING_WHITESPACE)
execute_process(COMMAND ${GIT_EXECUTABLE} -C "${BOZ_VITAGL_DIR}" diff --quiet HEAD origin/master RESULT_VARIABLE BOZ_VITAGL_DIFF_RESULT)
if(BOZ_VITAGL_STATUS)
  set(BOZ_VITAGL_UPSTREAM_STATUS "dirty")
elseif(BOZ_VITAGL_DIFF_RESULT EQUAL 0)
  set(BOZ_VITAGL_UPSTREAM_STATUS "clean, matches origin/master")
else()
  set(BOZ_VITAGL_UPSTREAM_STATUS "clean, differs from origin/master")
endif()

set(BOZ_VITASDK_VERSION_INFO "")
if(EXISTS "$ENV{VITASDK}/version_info.txt")
  file(READ "$ENV{VITASDK}/version_info.txt" BOZ_VITASDK_VERSION_INFO)
endif()

file(MAKE_DIRECTORY "${BOZ_LGPL_WORK_DIR}")
configure_file(cmake/LgplRelink.cmake.in "${BOZ_LGPL_WORK_DIR}/relink.cmake" @ONLY)
configure_file(cmake/LgplLibsReadme.md.in "${BOZ_LGPL_WORK_DIR}/lgpl-libs-README.md" @ONLY)
configure_file(cmake/LgplRelinkReadme.md.in "${BOZ_LGPL_WORK_DIR}/README.md" @ONLY)
configure_file(cmake/ThirdPartyNotices.txt.in "${BOZ_LGPL_WORK_DIR}/THIRD-PARTY-NOTICES.txt" @ONLY)
configure_file(cmake/AssembleLgplRelinkKit.cmake.in "${BOZ_LGPL_WORK_DIR}/assemble.cmake" @ONLY)
configure_file(cmake/ValidateLgplRelinkKit.cmake.in "${BOZ_LGPL_WORK_DIR}/validate.cmake" @ONLY)

add_custom_target(
  boz_lgpl_app_object
  COMMAND ${CMAKE_COMMAND} -E make_directory "${BOZ_LGPL_WORK_DIR}"
  COMMAND ${CMAKE_CXX_COMPILER} -r $<TARGET_OBJECTS:boz_vita_objects> -o "${BOZ_LGPL_APP_OBJECT}"
  BYPRODUCTS "${BOZ_LGPL_APP_OBJECT}"
  DEPENDS boz_vita_objects
  COMMAND_EXPAND_LISTS VERBATIM)

add_custom_target(
  boz_vitagl_source_zip
  COMMAND ${CMAKE_COMMAND} -E make_directory "${BOZ_LGPL_WORK_DIR}"
  COMMAND ${GIT_EXECUTABLE} -C "${BOZ_VITAGL_DIR}" archive --format=zip --prefix=vitagl/ --output "${BOZ_VITAGL_SOURCE_ZIP}" HEAD
  BYPRODUCTS "${BOZ_VITAGL_SOURCE_ZIP}"
  VERBATIM)

add_custom_target(
  boz_standalone_vpk
  COMMAND ${CMAKE_COMMAND} -E make_directory "${BOZ_DIST_DIR}"
  COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_BINARY_DIR}/${VITA_VPKNAME}.vpk" "${BOZ_STANDALONE_VPK}"
  BYPRODUCTS "${BOZ_STANDALONE_VPK}"
  DEPENDS ${VITA_VPKNAME}.vpk-vpk
  VERBATIM)

add_custom_target(
  boz_lgpl_relink_kit
  COMMAND ${CMAKE_COMMAND} -P "${BOZ_LGPL_WORK_DIR}/assemble.cmake"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${BOZ_DIST_DIR}"
  COMMAND ${CMAKE_COMMAND} -E tar cf "${BOZ_LGPL_RELINK_ZIP}" --format=zip "${BOZ_LGPL_KIT_NAME}"
  BYPRODUCTS "${BOZ_LGPL_RELINK_ZIP}"
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
  DEPENDS boz_lgpl_app_object
          boz_vitagl_source_zip
          boz_livearea_bgapp_stub
          "${BOZ_LGPL_WORK_DIR}/relink.cmake"
          "${BOZ_LGPL_WORK_DIR}/lgpl-libs-README.md"
          "${BOZ_LGPL_WORK_DIR}/README.md"
          "${BOZ_LGPL_WORK_DIR}/THIRD-PARTY-NOTICES.txt"
          boz_vitagl
  VERBATIM)
add_custom_target(
  validate_lgpl_relink_kit
  COMMAND ${CMAKE_COMMAND} -P "${BOZ_LGPL_WORK_DIR}/validate.cmake"
  DEPENDS boz_standalone_vpk boz_lgpl_relink_kit
  VERBATIM)
add_custom_target(release DEPENDS boz_standalone_vpk validate_lgpl_relink_kit)

if(PSVITAIP)
  add_custom_target(
    send
    COMMAND echo destroy | nc ${PSVITAIP} 1338
    COMMAND echo destroy | nc ${PSVITAIP} 1338
    COMMAND curl -q -T eboot.bin ftp://${PSVITAIP}:1337/ux0:/app/${VITA_TITLEID}/
    COMMAND echo launch ${VITA_TITLEID} | nc ${PSVITAIP} 1338
    DEPENDS ${VITA_VPKNAME}.vpk-vpk)

  add_custom_target(
    send_kvdb
    COMMAND echo destroy | nc ${PSVITAIP} 1338
    COMMAND curl -q -T eboot.bin ftp://${PSVITAIP}:1337/ux0:/app/${VITA_TITLEID}/
    COMMAND echo launch ux0:/app/${VITA_TITLEID}/eboot.bin | nc ${PSVITAIP} 1338
    DEPENDS ${VITA_VPKNAME}.vpk-vpk)

  add_custom_target(reboot COMMAND echo reboot | nc ${PSVITAIP} 1338)

  if(PARSECOREPATH)
    add_custom_target(
      dump
      COMMAND ${CMAKE_SOURCE_DIR}/extras/scripts/get_dump.sh ${PSVITAIP}
      COMMAND python3 ${PARSECOREPATH} coredump ${CMAKE_PROJECT_NAME})
  endif()
endif()
