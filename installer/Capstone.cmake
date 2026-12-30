# Локальный декодер инструкций для сборок OpenOCD без поддержки дизассемблера.
include_guard(GLOBAL)
include(FetchContent)

function(fw_add_capstone)
    set(PROJECT_VERSION "5.0.7")
    set(archive "${CMAKE_BINARY_DIR}/_deps/capstone-${PROJECT_VERSION}.tar.gz")
    if(NOT EXISTS "${archive}")
        set(archive "https://codeload.github.com/capstone-engine/capstone/tar.gz/refs/tags/${PROJECT_VERSION}")
    endif()
    FetchContent_Declare(capstone
        URL "${archive}"
        URL_HASH SHA256=6427a724726d161d1e05fb49fff8cd0064f67836c04ffca3c11d6d859e719caa
        DOWNLOAD_EXTRACT_TIMESTAMP FALSE
        TLS_VERIFY TRUE
    )
    set(BUILD_SHARED_LIBS OFF)
    set(BUILD_STATIC_LIBS ON)
    set(BUILD_STATIC_RUNTIME ON)
    set(CAPSTONE_ARCHITECTURE_DEFAULT OFF)
    set(CAPSTONE_ARM_SUPPORT ON)
    set(CAPSTONE_BUILD_TESTS OFF)
    set(CAPSTONE_BUILD_CSTOOL OFF)
    set(CAPSTONE_BUILD_CSTEST OFF)
    set(CAPSTONE_INSTALL OFF)
    FetchContent_MakeAvailable(capstone)
    install(FILES "${capstone_SOURCE_DIR}/LICENSE.TXT" "${capstone_SOURCE_DIR}/LICENSE_LLVM.TXT"
        DESTINATION licenses/capstone)
endfunction()

fw_add_capstone()
