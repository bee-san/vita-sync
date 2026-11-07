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
    set(VITA_APP_NAME "Vita Sync")
    set(VITA_TITLEID "VSYN00001")
    set(VITA_VERSION "01.00")
    set(VITA_LIBS SceNet_stub SceNetCtl_stub SceSysmodule_stub SceRtc_stub SceIofilemgr_stub
        SceLibKernel_stub SceKernelThreadMgr_stub SceSysmem_stub SceProcessmgr_stub)

    # The background app (eboot2.bin): its own process beside games, nothing in SceShell. The boot
    # parameters and both SFOs follow GrapheneCt's BGFTP, a background app known to work:
    # attribute 3 and a system-mode memory budget (in KiB) for eboot2.bin, category gdd in
    # param2.sfo, and the launcher's ATTRIBUTE 0x1009000 / ATTRIBUTE_MINOR 17.
    set(BG_TITLEID "VSYN00002")
    add_executable(vita_sync_bg src/bgapp_vita.c src/plat_vita.c ${CORE})
    target_compile_options(vita_sync_bg PRIVATE ${WARN})
    target_link_libraries(vita_sync_bg PRIVATE mbedtls mbedx509 mbedcrypto ${VITA_LIBS} SceNotificationUtil_stub)
    # vita_create_self is a macro that appends to VITA_MAKE_FSELF_FLAGS in this scope, so each
    # SELF's flags (-at, -m, -s) would leak into the next one: restore them after each call.
    set(FSELF_FLAGS "${VITA_MAKE_FSELF_FLAGS}")
    vita_create_self(eboot2.bin vita_sync_bg UNSAFE ATTRIBUTE 3 MEMSIZE 0x1000)
    set(VITA_MAKE_FSELF_FLAGS "${FSELF_FLAGS}")
    add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/param2.sfo
        COMMAND ${VITA_MKSFOEX} -e
            -s APP_VER=${VITA_VERSION} -d ATTRIBUTE=528384 -d ATTRIBUTE2=0 -s CATEGORY=gdd
            -s CONTENT_ID=VS0000-${BG_TITLEID}_00-VITASYNCBGAPP000
            -s INSTALL_DIR_ADDCONT=${VITA_TITLEID} -s INSTALL_DIR_SAVEDATA=${VITA_TITLEID}
            -d PARENTAL_LEVEL=1 -d REGION_DENY=0 -d SAVEDATA_MAX_SIZE=1048576
            -s STITLE=VitaSync_bg -s TITLE=VitaSync_bg -s TITLE_ID=${BG_TITLEID} -s VERSION=01.00
            ${CMAKE_CURRENT_BINARY_DIR}/param2.sfo # with -e there is no TITLE argument
        COMMENT "Generating param2.sfo for the background app"
        VERBATIM)
    add_custom_target(param2_sfo ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/param2.sfo)

    # The app (eboot.bin): syncs when opened, starts the background app, manual upload.
    add_executable(vita_sync src/main_vita.c src/plat_vita.c src/debugScreen.c ${CORE})
    target_compile_options(vita_sync PRIVATE ${WARN})
    target_link_libraries(vita_sync PRIVATE mbedtls mbedx509 mbedcrypto ${VITA_LIBS}
        SceCtrl_stub SceDisplay_stub SceBgAppUtil_stub)
    vita_create_self(eboot.bin vita_sync)
    set(VITA_MAKE_FSELF_FLAGS "${FSELF_FLAGS}")
    set(VITA_MKSFOEX_FLAGS "${VITA_MKSFOEX_FLAGS} -d ATTRIBUTE=16814080 -d ATTRIBUTE_MINOR=17")
    vita_create_vpk(vita_sync.vpk ${VITA_TITLEID} eboot.bin
        VERSION ${VITA_VERSION}
        NAME ${VITA_APP_NAME}
        FILE ${CMAKE_CURRENT_BINARY_DIR}/eboot2.bin eboot2.bin
             ${CMAKE_CURRENT_BINARY_DIR}/param2.sfo sce_sys/param2.sfo
             sce_sys/icon0.png sce_sys/icon0.png
             sce_sys/livearea/contents/bg.png sce_sys/livearea/contents/bg.png
             sce_sys/livearea/contents/startup.png sce_sys/livearea/contents/startup.png
             sce_sys/livearea/contents/template.xml sce_sys/livearea/contents/template.xml)
    if(TARGET vita_sync.vpk-vpk) # vita.cmake's target names on CMake >= 3.20
        add_dependencies(vita_sync.vpk-vpk eboot2.bin-self param2_sfo)
    else()
        add_dependencies(vita_sync.vpk eboot2.bin param2_sfo)
    endif()
endif()
