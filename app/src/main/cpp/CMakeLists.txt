cmake_minimum_required(VERSION 3.22.1)
project("sc55-pocket-android")

# AGP 的 RelWithDebInfo 会在后面再追加 -O2，把 cppFlags 里的 -O3 覆盖掉；
# 这里显式固定为 -O3。
set(CMAKE_C_FLAGS_RELWITHDEBINFO "-O3 -g -DNDEBUG" CACHE STRING "" FORCE)
set(CMAKE_CXX_FLAGS_RELWITHDEBINFO "-O3 -g -DNDEBUG" CACHE STRING "" FORCE)
set(CMAKE_C_FLAGS_RELEASE "-O3 -DNDEBUG" CACHE STRING "" FORCE)
set(CMAKE_CXX_FLAGS_RELEASE "-O3 -DNDEBUG" CACHE STRING "" FORCE)

set(UP "${CMAKE_CURRENT_SOURCE_DIR}/upstream")

include_directories(
        "${UP}/vendor/gs55"
        "${UP}/port"
        "${UP}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}")

add_library(sc55-pocket SHARED
        bridge.c
        audio_android.c
        imu_android.c
        "${UP}/vendor/gs55/sc55_patch.cpp"
        "${UP}/vendor/gs55/sha/sha224-256.c"
        "${UP}/port/GS55Engine.cpp"
        "${UP}/port/lcd_raster.cpp"
        "${UP}/port/core_api.cpp"
        "${UP}/src/gfx.c"
        "${UP}/src/ui.c"
        "${UP}/src/smf.c"
        "${UP}/src/eq.c"
        "${UP}/src/i18n.c")

# ARMv7 打开 NEON，走 4 路并行渲染；引擎在无 NEON 时还有标量回退路径
if(ANDROID_ABI STREQUAL "armeabi-v7a")
    target_compile_options(sc55-pocket PRIVATE -mfpu=neon -mfloat-abi=softfp)
endif()

find_library(OPENSLES_LIB OpenSLES)
find_library(ANDROID_LIB android)
find_library(LOG_LIB log)

target_link_libraries(sc55-pocket
        ${OPENSLES_LIB}
        ${ANDROID_LIB}
        ${LOG_LIB}
        m)
