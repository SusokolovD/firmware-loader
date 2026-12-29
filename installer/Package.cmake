# Вызывается CPack после подготовки чистого дерева установки.
cmake_minimum_required(VERSION 3.24)

set(source "${CPACK_FW_SOURCE_DIR}")
set(stage "${CPACK_TEMPORARY_DIRECTORY}")
set(output "${CPACK_TOPLEVEL_DIRECTORY}")
if(DEFINED ENV{ISCC} AND NOT "$ENV{ISCC}" STREQUAL "")
    file(TO_CMAKE_PATH "$ENV{ISCC}" compiler)
else()
    find_program(compiler NAMES ISCC.exe
        HINTS "$ENV{LOCALAPPDATA}/Programs" "$ENV{ProgramFiles}" "$ENV{ProgramFiles\(x86\)}"
        PATH_SUFFIXES "Inno Setup 7" "Inno Setup 6")
endif()
if(NOT compiler OR NOT EXISTS "${compiler}")
    message(FATAL_ERROR "Install Inno Setup 7 or set ISCC to the full path of ISCC.exe.")
endif()

# Пользовательские файлы, архивы и снимки интерфейса в исходный комплект не входят.
foreach(name IN ITEMS "FirmwareLoader.exe" "fwloader.exe" "VERSION" "config/catalog.json"
        "openocd-builds/xpack/bin/openocd.exe" "openocd-builds/xpack/bin/libusb-1.0.dll"
        "openocd-builds/xpack/bin/libftdi1.dll" "openocd-builds/espressif/bin/openocd.exe"
        "openocd/bin/openocd.exe" "openocd/share/openocd/scripts/board/microsemi-cortex-m3.cfg")
    if(NOT EXISTS "${stage}/${name}")
        message(FATAL_ERROR "Missing installer input: ${stage}/${name}")
    endif()
endforeach()
foreach(scripts IN ITEMS "openocd-builds/xpack/openocd/scripts" "openocd-builds/espressif/share/openocd/scripts"
        "openocd/share/openocd/scripts")
    foreach(cfg IN ITEMS "interface/jlink.cfg" "target/1986ве1т.cfg")
        if(NOT EXISTS "${stage}/${scripts}/${cfg}")
            message(FATAL_ERROR "Missing OpenOCD script: ${scripts}/${cfg}")
        endif()
    endforeach()
endforeach()
file(STRINGS "${stage}/VERSION" version LIMIT_COUNT 1)
if(NOT version STREQUAL CPACK_PACKAGE_VERSION)
    message(FATAL_ERROR "Reconfigure CMake after changing VERSION.")
endif()
execute_process(COMMAND "${stage}/fwloader.exe" --version --json
    OUTPUT_VARIABLE report COMMAND_ERROR_IS_FATAL ANY TIMEOUT 15)
string(JSON cli_version GET "${report}" version)
if(NOT cli_version STREQUAL version)
    message(FATAL_ERROR "CLI version mismatch. Rebuild before packaging.")
endif()
set(usb "${source}/UsbDriverTool")
foreach(name IN ITEMS "UsbDriverTool.exe" "UsbDriverTool.exe.config" "WinUSB/driver.xml" "WinUSB_Mini/driver.xml")
    if(NOT EXISTS "${usb}/${name}")
        message(FATAL_ERROR "Missing USB Driver Tool package file: ${usb}/${name}")
    endif()
endforeach()
file(COPY "${usb}" DESTINATION "${stage}" PATTERN "*.zip" EXCLUDE PATTERN "*.log" EXCLUDE)
file(TO_NATIVE_PATH "${stage}" native_stage)
file(TO_NATIVE_PATH "${output}" native_output)
message(STATUS "Compiling Firmware Loader ${version} with ${compiler}")
execute_process(COMMAND "${compiler}" -Q "-DStageDir=${native_stage}" "-DFirmwareVersion=${version}"
        "-O${native_output}" "-F${CPACK_PACKAGE_FILE_NAME}" "${source}/installer/FirmwareLoader.iss"
    COMMAND_ERROR_IS_FATAL ANY)
set(CPACK_EXTERNAL_BUILT_PACKAGES "${output}/${CPACK_PACKAGE_FILE_NAME}.exe")
