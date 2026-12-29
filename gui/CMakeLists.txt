# scutclient Qt 图形前端（独立工程）
#   cmake -S gui -B build-gui-Release -DCMAKE_BUILD_TYPE=Release
#   cmake --build build-gui-Release -j
#   ctest --test-dir build-gui-Release --output-on-failure
cmake_minimum_required(VERSION 3.21)

project(scutclient-gui VERSION 4.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Qml Quick QuickControls2 Network Svg Test)
qt_standard_project_setup(REQUIRES 6.5)
if(QT_KNOWN_POLICY_QTP0004)
    qt_policy(SET QTP0004 NEW) # QML 文件在 qml/ 子目录，为其生成 qmldir
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-Wall> $<$<COMPILE_LANGUAGE:CXX>:-Wextra>)
endif()

# 仓库根目录（C 后端源码与 build/scutclient 所在处）
get_filename_component(SCUTCLIENT_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)

# mock 后端源文件由另一个模块提供；可用 -DSCUTCLIENT_MOCK_SOURCE=... 覆盖（仅用于开发调试）
set(SCUTCLIENT_MOCK_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/mock/mock_scutclient.cpp"
    CACHE FILEPATH "Source file of the mock scutclient backend")

# ---------------------------------------------------------------------------
# 核心逻辑静态库：不含 QML 注册宏，可单独测试
# ---------------------------------------------------------------------------
qt_add_library(scutclient-core STATIC
    src/logparser.h src/logparser.cpp
    src/capability.h src/capability.cpp
    src/nicselector.h src/nicselector.cpp
    src/netprofile.h src/netprofile.cpp
    src/reachmonitor.h src/reachmonitor.cpp
)
target_include_directories(scutclient-core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(scutclient-core PUBLIC Qt6::Core Qt6::Network)

# 带 QML_ELEMENT 的类。GUI 目标把它们放进 qt_add_qml_module 的 SOURCES；
# tst_controller 直接再编译一次（不经过 QML 类型注册，宏只是普通的 classinfo）。
set(SCUTCLIENT_QML_CLASS_SOURCES
    src/appsettings.h src/appsettings.cpp
    src/clientcontroller.h src/clientcontroller.cpp
    src/interfacemodel.h src/interfacemodel.cpp
    src/logmodel.h src/logmodel.cpp
)

# ---------------------------------------------------------------------------
# mock 后端（纯 C++，不链接 Qt），输出到构建目录根
# ---------------------------------------------------------------------------
set(SCUTCLIENT_HAVE_MOCK OFF)
if(EXISTS "${SCUTCLIENT_MOCK_SOURCE}")
    set(SCUTCLIENT_HAVE_MOCK ON)
    add_executable(mock_scutclient "${SCUTCLIENT_MOCK_SOURCE}")
    set_target_properties(mock_scutclient PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
        AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
else()
    message(STATUS "Mock backend source not found (${SCUTCLIENT_MOCK_SOURCE}); skipping mock_scutclient and tst_controller")
endif()

# ---------------------------------------------------------------------------
# GUI 可执行文件 + QML 模块 ScutClient
# ---------------------------------------------------------------------------
file(GLOB QML_FILES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} CONFIGURE_DEPENDS qml/*.qml)
file(GLOB ICON_FILES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} CONFIGURE_DEPENDS qml/icons/*.svg)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/qml/Theme.qml")
    set_source_files_properties(qml/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
endif()
if(NOT QML_FILES)
    message(WARNING "No QML files found in ${CMAKE_CURRENT_SOURCE_DIR}/qml; the GUI will not be able to load Main.qml")
endif()

qt_add_executable(scutclient-gui src/main.cpp)

set(_qml_module_args
    URI ScutClient
    VERSION 1.0
    SOURCES
        ${SCUTCLIENT_QML_CLASS_SOURCES}
        src/trayicon.h src/trayicon.cpp
)
if(QML_FILES)
    list(APPEND _qml_module_args QML_FILES ${QML_FILES})
endif()
if(ICON_FILES)
    list(APPEND _qml_module_args RESOURCES ${ICON_FILES})
endif()
qt_add_qml_module(scutclient-gui ${_qml_module_args})

target_compile_definitions(scutclient-gui PRIVATE
    SCUTCLIENT_SOURCE_DIR="${SCUTCLIENT_SOURCE_DIR}"
    SCUTCLIENT_GUI_VERSION="${PROJECT_VERSION}"
)
if(SCUTCLIENT_HAVE_MOCK)
    target_compile_definitions(scutclient-gui PRIVATE MOCK_SCUTCLIENT_PATH="$<TARGET_FILE:mock_scutclient>")
    add_dependencies(scutclient-gui mock_scutclient)
endif()

target_link_libraries(scutclient-gui PRIVATE
    scutclient-core
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::Network Qt6::Svg
)

# 动态链接的 Qt（发行版自带）在运行时从系统 QML 目录加载插件，不需要 qmlimportscanner 去链接插件；
# Debian/Ubuntu 也不提供这些插件的 CMake 目标，扫描只会刷出一长串 "will not be linked" 警告。
get_target_property(_qt_core_type Qt6::Core TYPE)
if(NOT _qt_core_type STREQUAL "STATIC_LIBRARY")
    set_target_properties(scutclient-gui PROPERTIES QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
endif()

# ---------------------------------------------------------------------------
# 单文件发布：把 C 后端编进 GUI 的资源里，运行时释放到 ~/.local/share/scutclient/
# ---------------------------------------------------------------------------
option(SCUTCLIENT_EMBED_BACKEND "Embed the scutclient backend binary into scutclient-gui" ON)
if(SCUTCLIENT_EMBED_BACKEND)
    set(_backend_srcs auth.c drcom.c functions.c info.c main.c md5.c tracelog.c)
    list(TRANSFORM _backend_srcs PREPEND "${SCUTCLIENT_SOURCE_DIR}/src/")
    add_executable(scutclient-backend ${_backend_srcs})
    set(_backend_dir "${CMAKE_BINARY_DIR}/backend")
    set_target_properties(scutclient-backend PROPERTIES
        OUTPUT_NAME scutclient
        RUNTIME_OUTPUT_DIRECTORY "${_backend_dir}"
        AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    # 与顶层工程相同的编译选项
    target_compile_options(scutclient-backend PRIVATE -Os -Wall)
    if(CMAKE_BUILD_TYPE STREQUAL "Release" OR CMAKE_BUILD_TYPE STREQUAL "MinSizeRel")
        target_link_options(scutclient-backend PRIVATE -s)
    endif()

    set(_backend_bin "${_backend_dir}/scutclient")
    set_source_files_properties("${_backend_bin}" PROPERTIES GENERATED TRUE QT_RESOURCE_ALIAS scutclient)
    qt_add_resources(scutclient-gui embedded_backend PREFIX /backend FILES "${_backend_bin}")
    add_dependencies(scutclient-gui scutclient-backend)
    target_compile_definitions(scutclient-gui PRIVATE SCUTCLIENT_EMBEDDED_BACKEND=1)
endif()

# ---------------------------------------------------------------------------
# 测试
# ---------------------------------------------------------------------------
enable_testing()

qt_add_executable(tst_logparser tests/tst_logparser.cpp)
target_link_libraries(tst_logparser PRIVATE scutclient-core Qt6::Test)
add_test(NAME tst_logparser COMMAND tst_logparser)
set_tests_properties(tst_logparser PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

qt_add_executable(tst_nicselector tests/tst_nicselector.cpp)
target_link_libraries(tst_nicselector PRIVATE scutclient-core Qt6::Test)
add_test(NAME tst_nicselector COMMAND tst_nicselector)
set_tests_properties(tst_nicselector PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

qt_add_executable(tst_reachmonitor tests/tst_reachmonitor.cpp)
target_link_libraries(tst_reachmonitor PRIVATE scutclient-core Qt6::Test)
add_test(NAME tst_reachmonitor COMMAND tst_reachmonitor)
set_tests_properties(tst_reachmonitor PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

if(SCUTCLIENT_HAVE_MOCK)
    qt_add_executable(tst_controller tests/tst_controller.cpp ${SCUTCLIENT_QML_CLASS_SOURCES})
    target_compile_definitions(tst_controller PRIVATE
        MOCK_SCUTCLIENT_PATH="$<TARGET_FILE:mock_scutclient>"
        SCUTCLIENT_SOURCE_DIR="${SCUTCLIENT_SOURCE_DIR}"
    )
    target_link_libraries(tst_controller PRIVATE scutclient-core Qt6::Qml Qt6::Network Qt6::Test)
    add_dependencies(tst_controller mock_scutclient)
    if(NOT _qt_core_type STREQUAL "STATIC_LIBRARY")
        set_target_properties(tst_controller PROPERTIES QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
    endif()
    add_test(NAME tst_controller COMMAND tst_controller)
    set_tests_properties(tst_controller PROPERTIES
        TIMEOUT 300
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SCUTCLIENT_MOCK_FAST=1;SCUTCLIENT_MOCK_HEARTBEAT=1")
endif()
