cmake_minimum_required(VERSION 3.24)

# Новая папка исключает случайное использование DLL и профилей от предыдущего запуска.
string(RANDOM LENGTH 10 ALPHABET "abcdefghijklmnopqrstuvwxyz0123456789" suffix)
set(folder "${CMAKE_CURRENT_BINARY_DIR}/standalone-${suffix}")
file(MAKE_DIRECTORY "${folder}")
set(ENV{PATH} "$ENV{SystemRoot}/System32;$ENV{SystemRoot}")
file(COPY_FILE "${CLI}" "${folder}/fwloader.exe")
execute_process(COMMAND "${folder}/fwloader.exe" targets --json
    WORKING_DIRECTORY "${folder}" COMMAND_ERROR_IS_FATAL ANY TIMEOUT 10 OUTPUT_VARIABLE report)
string(JSON targets LENGTH "${report}" targets)
if(targets LESS 6)
    message(FATAL_ERROR "Embedded catalog incomplete")
endif()
file(COPY_FILE "${GUI}" "${folder}/FirmwareLoader.exe")
execute_process(COMMAND "${folder}/FirmwareLoader.exe" --ui-test -platform offscreen
    WORKING_DIRECTORY "${folder}" COMMAND_ERROR_IS_FATAL ANY TIMEOUT 20)
file(REMOVE "${folder}/FirmwareLoader.exe" "${folder}/fwloader.exe")
