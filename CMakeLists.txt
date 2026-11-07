cmake_minimum_required(VERSION 3.16)

if(NOT DEFINED CMAKE_TOOLCHAIN_FILE AND NOT HOST_BUILD)
    if(DEFINED ENV{VITASDK})
        set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "toolchain file")
    else()
        message(FATAL_ERROR "Set VITASDK, or pass -DHOST_BUILD=ON for the Linux test build")
    endif()
endif()

project(vita_sync C)
set(CMAKE_C_STANDARD 11)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# Mbed TLS 3.6.x source; tools/get_mbedtls.sh puts it here.
set(MBEDTLS_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/mbedtls-3.6.7" CACHE PATH "Mbed TLS 3.6.x source")
set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(GEN_FILES OFF CACHE BOOL "" FORCE)
set(MBEDTLS_USER_CONFIG_FILE "${CMAKE_CURRENT_SOURCE_DIR}/src/mbedtls_user_config.h" CACHE FILEPATH "" FORCE)
add_subdirectory("${MBEDTLS_SOURCE}" mbedtls EXCLUDE_FROM_ALL)

set(CORE src/sync.c src/watch.c src/config.c src/sigv4.c src/http.c src/tls.c src/util.c)
set(WARN -Wall -Wextra -Wno-unused-parameter)

if(HOST_BUILD)
    add_executable(vitasync_host src/main_host.c ${CORE})
    target_compile_options(vitasync_host PRIVATE ${WARN} -g)
    target_link_libraries(vitasync_host PRIVATE mbedtls mbedx509 mbedcrypto)
else()
    include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(VITA_APP_NAME "Vita Sync")
    # 00001/00002 were used by test builds whose param2.sfo the system refused (see below).
    set(VITA_TITLEID "VSYN00011")
    set(BG_TITLEID "VSYN00012")
    set(CONTENT_LABEL "VITASYNCBGAPP000") # one label for both content IDs, as BGFTP does
    set(VITA_VERSION "01.00")
    set(VITA_LIBS SceNet_stub SceNetCtl_stub SceSysmodule_stub SceRtc_stub SceIofilemgr_stub
        SceLibKernel_stub SceKernelThreadMgr_stub SceSysmem_stub SceProcessmgr_stub)
    set(OUT ${CMAKE_CURRENT_BINARY_DIR})

    # The background app (eboot2.bin): its own process beside games, nothing in SceShell. Its boot
    # parameters and both SFOs follow GrapheneCt's BGFTP, a background app known to work:
    # attribute 3 and a system-mode memory budget (in KiB) for eboot2.bin, category gdd in
    # param2.sfo, category gdc and ATTRIBUTE 0x1009000 / ATTRIBUTE_MINOR 17 in param.sfo.
    add_executable(vita_sync_bg src/bgapp_vita.c src/plat_vita.c ${CORE})
    target_compile_options(vita_sync_bg PRIVATE ${WARN})
    target_link_libraries(vita_sync_bg PRIVATE mbedtls mbedx509 mbedcrypto ${VITA_LIBS} SceNotificationUtil_stub)
    # vita_create_self is a macro that appends to VITA_MAKE_FSELF_FLAGS in this scope, so each
    # SELF's flags (-at, -m, -s) would leak into the next one: restore them after each call.
    set(FSELF_FLAGS "${VITA_MAKE_FSELF_FLAGS}")
    vita_create_self(eboot2.bin vita_sync_bg UNSAFE ATTRIBUTE 3 MEMSIZE 0x1000)
    set(VITA_MAKE_FSELF_FLAGS "${FSELF_FLAGS}")

    # The app (eboot.bin): syncs when opened, starts the background app, manual upload.
    add_executable(vita_sync src/main_vita.c src/plat_vita.c src/debugScreen.c ${CORE})
    target_compile_options(vita_sync PRIVATE ${WARN})
    target_link_libraries(vita_sync PRIVATE mbedtls mbedx509 mbedcrypto ${VITA_LIBS}
        SceCtrl_stub SceDisplay_stub SceBgAppUtil_stub)
    vita_create_self(eboot.bin vita_sync)
    set(VITA_MAKE_FSELF_FLAGS "${FSELF_FLAGS}")

    # Both SFOs come from tools/make_sfo.py, not vita-mksfoex: its TITLE, STITLE and CONTENT_ID
    # fields are smaller than Sony's, and the system refused to install the VPK with such a
    # param2.sfo (0x80101104). make_sfo.py reproduces BGFTP's SFOs byte for byte.
    set(MAKE_SFO ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/make_sfo.py)
    set(SFO_COMMON -s APP_VER=${VITA_VERSION} -d ATTRIBUTE2=0 -d PARENTAL_LEVEL=1 -d REGION_DENY=0
        -d SAVEDATA_MAX_SIZE=1048576 -s VERSION=01.00)
    add_custom_command(OUTPUT ${OUT}/param.sfo
        COMMAND ${MAKE_SFO} ${OUT}/param.sfo ${SFO_COMMON}
            -d ATTRIBUTE=16814080 -d ATTRIBUTE_MINOR=17 -s CATEGORY=gdc
            -s CONTENT_ID=VS0000-${VITA_TITLEID}_00-${CONTENT_LABEL} -d GC_RO_SIZE=0 -d GC_RW_SIZE=0
            -s PSP2_DISP_VER=03.600 -d PSP2_SYSTEM_VER=0x03600000
            -s STITLE=${VITA_APP_NAME} -s TITLE=${VITA_APP_NAME} -s TITLE_ID=${VITA_TITLEID}
        DEPENDS tools/make_sfo.py VERBATIM)
    add_custom_command(OUTPUT ${OUT}/param2.sfo
        COMMAND ${MAKE_SFO} ${OUT}/param2.sfo ${SFO_COMMON}
            -d ATTRIBUTE=528384 -s CATEGORY=gdd -s CONTENT_ID=VS0000-${BG_TITLEID}_00-${CONTENT_LABEL}
            -s INSTALL_DIR_ADDCONT=${VITA_TITLEID} -s INSTALL_DIR_SAVEDATA=${VITA_TITLEID}
            -s STITLE=VitaSync_bg -s TITLE=VitaSync_bg -s TITLE_ID=${BG_TITLEID}
        DEPENDS tools/make_sfo.py VERBATIM)

    set(LIVEAREA sce_sys/icon0.png sce_sys/livearea/contents/bg.png sce_sys/livearea/contents/startup.png
        sce_sys/livearea/contents/template.xml)
    set(PACK_FILES -a ${OUT}/eboot2.bin.out=eboot2.bin -a ${OUT}/param2.sfo=sce_sys/param2.sfo)
    foreach(f ${LIVEAREA})
        list(APPEND PACK_FILES -a ${CMAKE_CURRENT_SOURCE_DIR}/${f}=${f})
    endforeach()
    add_custom_command(OUTPUT ${OUT}/vita_sync.vpk
        COMMAND ${VITA_PACK_VPK} -s ${OUT}/param.sfo -b ${OUT}/eboot.bin.out ${PACK_FILES} ${OUT}/vita_sync.vpk
        DEPENDS ${OUT}/eboot.bin.out ${OUT}/eboot2.bin.out ${OUT}/param.sfo ${OUT}/param2.sfo ${LIVEAREA}
        COMMENT "Building vita_sync.vpk" VERBATIM)
    add_custom_target(vita_sync_vpk ALL DEPENDS ${OUT}/vita_sync.vpk)
endif()
