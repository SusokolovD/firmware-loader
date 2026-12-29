cmake_minimum_required(VERSION 3.24)

# Из корня проекта в x64 Native Tools Command Prompt:
# cmake -P installer/StaticDeps.cmake
if(NOT WIN32 OR NOT "$ENV{VSCMD_ARG_TGT_ARCH}" STREQUAL "x64")
    message(FATAL_ERROR "Run vcvars64.bat before building the dependencies")
endif()

# Стабильный вывод /showIncludes для CMake при локализованной установке MSVC.
set(ENV{VSLANG} 1033)

get_filename_component(work "${CMAKE_CURRENT_LIST_DIR}/../build-msvc/static-deps" ABSOLUTE)
set(prefix "${work}/install")
file(MAKE_DIRECTORY "${work}/downloads" "${work}/src" "${prefix}/licenses")

function(fetch_source package digest)
    set(archive "${work}/downloads/${package}.tar.gz")
    if(EXISTS "${archive}")
        file(SHA256 "${archive}" actual)
    endif()
    if(NOT actual STREQUAL digest)
        foreach(url IN LISTS ARGN)
            message(STATUS "Downloading ${url}")
            file(DOWNLOAD "${url}" "${archive}.part" TLS_VERIFY ON TIMEOUT 90 INACTIVITY_TIMEOUT 20 STATUS status)
            list(GET status 0 code)
            if(code EQUAL 0)
                file(SHA256 "${archive}.part" actual)
                if(actual STREQUAL digest)
                    file(RENAME "${archive}.part" "${archive}")
                    break()
                endif()
                message(STATUS "Unexpected SHA-256: ${actual}")
            else()
                message(STATUS "Download failed: ${status}")
            endif()
        endforeach()
    endif()
    if(NOT actual STREQUAL digest)
        message(FATAL_ERROR "No verified source archive for ${package}")
    endif()
    message(STATUS "Verified ${package} SHA-256 ${digest}")
    file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${work}/src")
endfunction()

# Контрольные суммы релизов опубликованы на https://zlib.net/ и https://www.libpng.org/pub/png/libpng.html
set(zlib zlib-1.4)
set(png libpng-1.6.59)
fetch_source("${zlib}" 02dd159783677a749c04adbdd02b55b8a2bcc7e054f51b76b549199a916ad584
    "https://zlib.net/${zlib}.tar.gz"
    "https://zlib.net/fossils/${zlib}.tar.gz"
    "https://github.com/madler/zlib/releases/download/v1.4/${zlib}.tar.gz")
fetch_source("${png}" 86a3e4b501f7f50e392c4e456ea158893e9a595b1c63eb88c7bb9f6cf8772dad
    "https://downloads.sourceforge.net/project/libpng/libpng16/1.6.59/${png}.tar.gz"
    "https://download.sourceforge.net/libpng/${png}.tar.gz")

function(build_static package target)
    set(build "${work}/build/${package}")
    execute_process(COMMAND "${CMAKE_COMMAND}" -G "NMake Makefiles"
        -S "${work}/src/${package}" -B "${build}"
        -DCMAKE_C_COMPILER=cl -DCMAKE_BUILD_TYPE=Release
        -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded
        "-DCMAKE_INSTALL_PREFIX=${prefix}"
        ${ARGN}
        COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND "${CMAKE_COMMAND}" --build "${build}" --target "${target}"
        COMMAND_ERROR_IS_FATAL ANY)
endfunction()

# Копируем только требуемые заголовки и архивы, не меняя каталоги Qt и системы.
file(MAKE_DIRECTORY "${prefix}/include" "${prefix}/lib")
build_static("${zlib}" zlibstatic -DZLIB_BUILD_TESTING=OFF -DZLIB_BUILD_SHARED=OFF -DZLIB_BUILD_STATIC=ON)
file(COPY_FILE "${work}/build/${zlib}/libzs.lib" "${prefix}/lib/zlibstatic.lib" ONLY_IF_DIFFERENT)
file(COPY_FILE "${work}/src/${zlib}/zlib.h" "${prefix}/include/zlib.h" ONLY_IF_DIFFERENT)
file(COPY_FILE "${work}/build/${zlib}/zconf.h" "${prefix}/include/zconf.h" ONLY_IF_DIFFERENT)
file(COPY_FILE "${work}/src/${zlib}/LICENSE" "${prefix}/licenses/zlib.txt" ONLY_IF_DIFFERENT)

build_static("${png}" png_static -DPNG_SHARED=OFF -DPNG_STATIC=ON -DPNG_TESTS=OFF -DPNG_TOOLS=OFF
    "-DPNG_LIBCONF_HEADER=${work}/src/${png}/scripts/pnglibconf.h.prebuilt"
    "-DZLIB_LIBRARY=${prefix}/lib/zlibstatic.lib"
    "-DZLIB_INCLUDE_DIR=${prefix}/include")
file(COPY_FILE "${work}/build/${png}/libpng16_static.lib" "${prefix}/lib/libpng16_static.lib" ONLY_IF_DIFFERENT)
file(COPY_FILE "${work}/src/${png}/png.h" "${prefix}/include/png.h" ONLY_IF_DIFFERENT)
file(COPY_FILE "${work}/src/${png}/pngconf.h" "${prefix}/include/pngconf.h" ONLY_IF_DIFFERENT)
file(COPY_FILE "${work}/build/${png}/pnglibconf.h" "${prefix}/include/pnglibconf.h" ONLY_IF_DIFFERENT)
file(COPY_FILE "${work}/src/${png}/LICENSE" "${prefix}/licenses/libpng.txt" ONLY_IF_DIFFERENT)
message(STATUS "MSVC x64 Release /MT: ${prefix}")
