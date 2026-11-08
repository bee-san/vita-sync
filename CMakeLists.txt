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

set(CORE src/sync.c src/config.c src/sigv4.c src/http.c src/tls.c src/util.c)
set(WARN -Wall -Wextra -Wno-unused-parameter)

if(HOST_BUILD)
    add_executable(vitasync_host src/main_host.c ${CORE})
    target_compile_options(vitasync_host PRIVATE ${WARN} -g)
    target_link_libraries(vitasync_host PRIVATE mbedtls mbedx509 mbedcrypto)
else()
    include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(VITA_APP_NAME "Vita Sync")
    # Keep the installed app's identity so this VPK updates existing Vita Sync installs.
    set(VITA_TITLEID "VSYN00011")
    set(CONTENT_LABEL "VITASYNCBGAPP000")
    set(VITA_VERSION "01.10")
    set(VITA_LIBS SceNet_stub SceNetCtl_stub SceSysmodule_stub SceRtc_stub SceIofilemgr_stub
        SceLibKernel_stub SceKernelThreadMgr_stub SceSysmem_stub SceProcessmgr_stub)
    set(OUT ${CMAKE_CURRENT_BINARY_DIR})

    # A normal foreground app: the system suspends it when another application is active.
    # There is no background executable, SFO, service or polling loop in the VPK.
    add_executable(vita_sync src/main_vita.c src/plat_vita.c src/debugScreen.c ${CORE})
    target_compile_options(vita_sync PRIVATE ${WARN})
    target_link_libraries(vita_sync PRIVATE mbedtls mbedx509 mbedcrypto ${VITA_LIBS}
        SceCtrl_stub SceDisplay_stub)
    vita_create_self(eboot.bin vita_sync)

    # Use the normal foreground category and VitaSDK's default foreground attributes.
    # Preserve the SFO field sizes and content ID from earlier Vita Sync installs.
    set(MAKE_SFO ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/make_sfo.py)
    set(SFO_COMMON -s APP_VER=${VITA_VERSION} -d ATTRIBUTE2=0 -d PARENTAL_LEVEL=1 -d REGION_DENY=0
        -d SAVEDATA_MAX_SIZE=1048576 -s VERSION=01.00)
    add_custom_command(OUTPUT ${OUT}/param.sfo
        COMMAND ${MAKE_SFO} ${OUT}/param.sfo ${SFO_COMMON}
            -d ATTRIBUTE=32768 -d ATTRIBUTE_MINOR=16 -s CATEGORY=gd
            -s CONTENT_ID=VS0000-${VITA_TITLEID}_00-${CONTENT_LABEL} -d GC_RO_SIZE=0 -d GC_RW_SIZE=0
            -s PSP2_DISP_VER=03.600 -d PSP2_SYSTEM_VER=0x03600000
            -s STITLE=${VITA_APP_NAME} -s TITLE=${VITA_APP_NAME} -s TITLE_ID=${VITA_TITLEID}
        DEPENDS tools/make_sfo.py VERBATIM)
    set(LIVEAREA sce_sys/icon0.png sce_sys/livearea/contents/bg.png sce_sys/livearea/contents/startup.png
        sce_sys/livearea/contents/template.xml)
    set(PACK_FILES)
    foreach(f ${LIVEAREA})
        list(APPEND PACK_FILES -a ${CMAKE_CURRENT_SOURCE_DIR}/${f}=${f})
    endforeach()
    add_custom_command(OUTPUT ${OUT}/vita_sync.vpk
        COMMAND ${VITA_PACK_VPK} -s ${OUT}/param.sfo -b ${OUT}/eboot.bin.out ${PACK_FILES} ${OUT}/vita_sync.vpk
        DEPENDS ${OUT}/eboot.bin.out ${OUT}/param.sfo ${LIVEAREA}
        COMMENT "Building vita_sync.vpk" VERBATIM)
    add_custom_target(vita_sync_vpk ALL DEPENDS ${OUT}/vita_sync.vpk)
endif()

