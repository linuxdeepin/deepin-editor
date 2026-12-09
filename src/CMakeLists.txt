if (NOT (${CMAKE_BUILD_TYPE} MATCHES "Debug"))
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -O3")
endif ()

# Sources files
file(GLOB HEADERS "${CMAKE_CURRENT_SOURCE_DIR}/*.h"  "encodes/*.h" "common/*.h" "controls/*.h" "editor/*.h" "editor/markdown/*.h" "webkit/*.h"  "thememodule/*.h" "widgets/*.h" "basepub/*.h")
file(GLOB SRCS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp" "encodes/*.cpp" "common/*.cpp" "controls/*.cpp" "editor/*.cpp" "editor/markdown/*.cpp" "webkit/*.cpp"  "thememodule/*.cpp" "widgets/*.cpp" "basepub/*.c")

include_directories(${CMAKE_CURRENT_SOURCE_DIR})
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/encodes)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/common)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/controls)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/editor)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/thememodule)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/widgets)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/basepub)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/dbus)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/../3rdparty/lib/include)

# Configure settings.json based on installation prefix
# 根据 CMAKE_INSTALL_PREFIX 设置主题默认路径
if(CMAKE_INSTALL_PREFIX MATCHES "^/opt/apps")
    # 玲珑环境：CMAKE_INSTALL_PREFIX = /opt/apps/org.deepin.editor/files/
    set(THEME_DEFAULT_PATH "${CMAKE_INSTALL_PREFIX}/share/deepin-editor/themes/deepin.theme")
    message(STATUS "Linglong build detected (PREFIX=${CMAKE_INSTALL_PREFIX}), theme default path: ${THEME_DEFAULT_PATH}")
else()
    # 普通环境：使用标准路径
    set(THEME_DEFAULT_PATH "/usr/share/deepin-editor/themes/deepin.theme")
    message(STATUS "Normal build (PREFIX=${CMAKE_INSTALL_PREFIX}), theme default path: ${THEME_DEFAULT_PATH}")
endif()

# 在构建时从模板生成 settings.json
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/settings.json.in"
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/settings.json"
    @ONLY
)

# Find the library
find_package(PkgConfig REQUIRED)

# OpenGLWidgets 为 Qt6 独有模块；Qt5 中 QOpenGLWidget 属于 QtOpenGL 模块
# （QOpenGLWidget 头文件名两代一致，仅 CMake 组件名不同）
set(qt_required_components Gui Widgets DBus Concurrent PrintSupport Svg Xml WebChannel Quick)
if (QT_DESIRED_VERSION MATCHES 6)
    list(APPEND qt_required_components Core5Compat OpenGLWidgets)
else()
    list(APPEND qt_required_components OpenGL)
endif()
find_package(Qt${QT_DESIRED_VERSION} REQUIRED COMPONENTS ${qt_required_components})
find_package(Dtk${DTK_VERSION_MAJOR} REQUIRED COMPONENTS Widget Core)
find_package(KF${KF_VERSION_MAJOR}Codecs REQUIRED)
find_package(KF${KF_VERSION_MAJOR}SyntaxHighlighting REQUIRED)

# WPE WebKit：C++ 侧直接实例化 libqtwpe 的 WPEQtView（QQuickItem）。
pkg_check_modules(WPE_DEPS REQUIRED IMPORTED_TARGET gobject-2.0 libsoup-3.0 wpe-1.0 wpe-webkit-2.0)
set(QTWPE_PLUGIN_DIR "/usr/lib/${CMAKE_LIBRARY_ARCHITECTURE}/qt6/qml/org/wpewebkit/qtwpe"
    CACHE PATH "path to qtwpe QML plugin directory")
find_library(QTWPE_LIBRARY NAMES qtwpe PATHS ${QTWPE_PLUGIN_DIR} NO_DEFAULT_PATH)
if(NOT QTWPE_LIBRARY)
    message(FATAL_ERROR "libqtwpe.so not found in ${QTWPE_PLUGIN_DIR} (install libqtwpe0)")
endif()

set(LINK_LIBS
    Qt${QT_VERSION_MAJOR}::Gui
    Qt${QT_VERSION_MAJOR}::Widgets
    Qt${QT_VERSION_MAJOR}::Xml
    Qt${QT_VERSION_MAJOR}::Svg
    Qt${QT_VERSION_MAJOR}::Concurrent
    Qt${QT_VERSION_MAJOR}::PrintSupport
    Qt${QT_VERSION_MAJOR}::DBus
    Qt${QT_VERSION_MAJOR}::WebChannel
    Qt${QT_VERSION_MAJOR}::Quick
    Dtk${DTK_VERSION_MAJOR}::Widget
    Dtk${DTK_VERSION_MAJOR}::Core
    KF${KF_VERSION_MAJOR}::Codecs
    KF${KF_VERSION_MAJOR}::SyntaxHighlighting
)

if (QT_DESIRED_VERSION MATCHES 6)
    list(APPEND LINK_LIBS Qt${QT_DESIRED_VERSION}::Core5Compat Qt${QT_DESIRED_VERSION}::OpenGLWidgets)
else()
    list(APPEND LINK_LIBS Qt${QT_DESIRED_VERSION}::OpenGL)
    include_directories(${Qt5Gui_PRIVATE_INCLUDE_DIRS})
endif()

find_package(ICU COMPONENTS i18n uc REQUIRED)

pkg_check_modules(chardet REQUIRED chardet)
include_directories(${chardet_INCLUDE_DIRS})
link_directories(${chardet_LIBRARY_DIRS})

# Tell CMake to create the executable
add_executable(deepin-editor ${SRCS} deepin-editor.qrc webkit/wpe.qrc)
# 注意：不要在 Release 下定义 QT_NO_DEBUG_OUTPUT——它会把 qCDebug 编译成硬性空操作
# （编译期 IsOutputEnabled=false），导致调试模式动态开到 debug 级也无法输出 qCDebug 日志；
# 分类日志关闭时仅有一次布尔判断开销（Qt 惰性求值），参数不会被计算
target_link_libraries(deepin-editor
    ${LINK_LIBS}
    ${chardet_LIBRARY_DIRS}
    ICU::i18n
    ICU::uc
    -lm
    uchardet
    dl
    chardet
    PkgConfig::WPE_DEPS
    ${QTWPE_LIBRARY}
)
set_property(TARGET deepin-editor APPEND PROPERTY BUILD_RPATH "${QTWPE_PLUGIN_DIR}")
set_property(TARGET deepin-editor APPEND PROPERTY INSTALL_RPATH "${QTWPE_PLUGIN_DIR}")


# translation files
TRANSLATION_GENERATE(QM_FILES ${CMAKE_SOURCE_DIR}/translations)
add_custom_target(${PROJECT_NAME}_qm_files DEPENDS ${QM_FILES})
add_dependencies(${PROJECT_NAME} ${PROJECT_NAME}_qm_files)

# Install translations
install(FILES ${QM_FILES} DESTINATION share/${PROJECT_NAME}/translations)

install(FILES ${APP_ICONPATH} DESTINATION ${CMAKE_INSTALL_PREFIX}/share/icons/hicolor/scalable/apps/)
install(FILES ${CMAKE_SOURCE_DIR}/src/images/deepin-editor.svg DESTINATION ${CMAKE_INSTALL_PREFIX}/share/icons/hicolor/scalable/apps/)

#代码覆盖率开关
if(CMAKE_COVERAGE_ARG STREQUAL "CMAKE_COVERAGE_ARG_ON")
  set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -g -Wall -fprofile-arcs -ftest-coverage")
  set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -g -Wall -fprofile-arcs -ftest-coverage")
endif()

# Install help manual
#if(${CMAKE_SYSTEM_PROCESSOR} MATCHES "loongarch64")
#    install(DIRECTORY ${CMAKE_SOURCE_DIR}/src/assets/loongarch64/deepin-editor DESTINATION /usr/share/deepin-manual/manual-assets/application/)
if(${CMAKE_SYSTEM_PROCESSOR} MATCHES "sw_64")
    install(DIRECTORY ${CMAKE_SOURCE_DIR}/src/assets/loongarch64/deepin-editor DESTINATION ${CMAKE_INSTALL_PREFIX}/share/deepin-manual/manual-assets/application/)
else()
    install(DIRECTORY ${CMAKE_SOURCE_DIR}/src/assets/deepin-editor DESTINATION ${CMAKE_INSTALL_PREFIX}/share/deepin-manual/manual-assets/application/)
endif()

install(TARGETS deepin-editor DESTINATION bin/)
install(FILES ${CMAKE_SOURCE_DIR}/deepin-editor.desktop DESTINATION ${CMAKE_INSTALL_PREFIX}/share/applications/)
install(DIRECTORY ${CMAKE_SOURCE_DIR}/src/themes DESTINATION ${CMAKE_INSTALL_PREFIX}/share/deepin-editor/)

# 安装 DConfig 配置文件，1040及以下的默认DTK环境不支持DConfig
set(DCONFIG_APPID org.deepin.editor)
file(GLOB DCONFIG_FILES "${CMAKE_SOURCE_DIR}/misc/configs/*.json")
if(DEFINED DSG_DATA_DIR)
    if (DTK_VERSION_MAJOR EQUAL "6")
        dtk_add_config_meta_files(APPID ${DCONFIG_APPID} FILES ${DCONFIG_FILES})
    else()
        dconfig_meta_files(APPID ${DCONFIG_APPID} FILES ${DCONFIG_FILES})
    endif()
    message("-- DConfig is supported by DTK")
else()
    install(FILES ${DCONFIG_FILES} DESTINATION ${CMAKE_INSTALL_PREFIX}/share/dsg/configs/${DCONFIG_APPID})
    message("-- DConfig is not supported by DTK")
endif()

# 添加KF5格式高亮配置文件，/usr/share/org.kde.syntax-highlighting/syntax/ 为所有用户可读取高亮配置的路径
install(DIRECTORY ${CMAKE_SOURCE_DIR}/misc/org.kde.syntax-highlighing/syntax
    DESTINATION ${KF5_HIGHLIGHT_INSTALL_PATH})
