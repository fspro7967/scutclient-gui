cmake_minimum_required(VERSION 3.16)
project(scutclient-lite VERSION 1.0.0 LANGUAGES C)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_C_STANDARD 11)
set(CORE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
set(BACKEND_SRCS src/backend.c ${CORE}/auth.c ${CORE}/drcom.c ${CORE}/functions.c ${CORE}/info.c
    ${CORE}/md5.c ${CORE}/tracelog.c)

if(WIN32)
    enable_language(RC)
    set(UI_SRCS src/main.c src/child.c src/config.c src/logview.c src/net.c src/logic.c res/app.rc)
    add_executable(scutclient-lite WIN32 ${UI_SRCS} ${BACKEND_SRCS} ${CORE}/platform_win32.c)
    # 界面相同，后端换成模拟的，用来在没有校园网的 Windows 上测试在线后的界面
    add_executable(scutclient-lite-mock WIN32 EXCLUDE_FROM_ALL ${UI_SRCS} tests/mock_backend.c)
    foreach(target scutclient-lite scutclient-lite-mock)
        target_compile_definitions(${target} PRIVATE _WIN32_WINNT=0x0A00 UNICODE _UNICODE
            _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_WARNINGS _WINSOCK_DEPRECATED_NO_WARNINGS
            APP_VERSION_MAJOR=${PROJECT_VERSION_MAJOR} APP_VERSION_MINOR=${PROJECT_VERSION_MINOR}
            APP_VERSION_PATCH=${PROJECT_VERSION_PATCH})
        target_link_libraries(${target} PRIVATE comctl32 uxtheme crypt32 shell32 shlwapi iphlpapi ws2_32 advapi32
            user32 gdi32)
        # 只依赖系统自带的 DLL，复制一个 exe 就能运行
        if(MSVC)
            set_property(TARGET ${target} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
            target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:C>:/utf-8 /O1 /Gy /W3>)
            target_link_options(${target} PRIVATE /MANIFEST:NO /OPT:REF /OPT:ICF) # 清单在 app.rc 里
        else()
            # 不用 -fdata-sections：MinGW 会因此把全零的数组也写进文件
            # 用系统 msvcrt 的 printf，而不是静态链接 MinGW 自带的实现
            target_compile_definitions(${target} PRIVATE __USE_MINGW_ANSI_STDIO=0)
            # msvcrt 把 %hhx 当作 %hx，用于 uint8_t 时结果相同，但编译器会警告
            set_source_files_properties(${CORE}/functions.c PROPERTIES COMPILE_OPTIONS "-Wno-format;-Wno-format-extra-args")
            target_compile_options(${target} PRIVATE
                $<$<COMPILE_LANGUAGE:C>:-Os -Wall -ffunction-sections -fno-asynchronous-unwind-tables>)
            target_link_options(${target} PRIVATE -static -s -Wl,--gc-sections
                -Wl,-Map,${CMAKE_CURRENT_BINARY_DIR}/${target}.map)
        endif()
    endforeach()
else()
    # 界面只能在 Windows 上编译；这里只编译与系统无关的部分，用于测试
    enable_testing()
    find_package(Threads REQUIRED)
    add_executable(test_logic tests/test_logic.c src/logic.c)
    target_compile_options(test_logic PRIVATE -Wall -Wextra)
    add_test(NAME logic COMMAND test_logic)
    add_executable(lite-backend tests/backend_main.c ${BACKEND_SRCS} ${CORE}/platform_linux.c)
    target_link_libraries(lite-backend PRIVATE Threads::Threads)
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_FOUND)
        add_test(NAME backend_e2e
            COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/backend_e2e.py $<TARGET_FILE:lite-backend>)
    endif()
endif()
