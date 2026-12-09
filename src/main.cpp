// SPDX-FileCopyrightText: 2011-2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ddlog.h"
#include "logger.h"
#include "environments.h"
#include "utils.h"
#include "window.h"
#include "urlinfo.h"
#include "editorapplication.h"
#include "performancemonitor.h"
#include "eventlogutils.h"
#include "common/utils.h"

#include <DApplication>
#include <DMainWindow>
#include <DWidgetUtil>
#include <DLog>
#include <DSettingsOption>

#include <QApplication>
#include <QCommandLineParser>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QScreen>
#include <QDebug>

#include <iostream>

DWIDGET_USE_NAMESPACE

int main(int argc, char *argv[])
{
    // 动态日志规则初始化：从 DConfig 读取 log_rules 并监听变更（调试模式），
    // 必须在任何日志打印之前实例化
    MLogger logger;

    qCDebug(appLog) << "Application starting with arguments:" << QCoreApplication::arguments();
    DCORE_USE_NAMESPACE
    PerformanceMonitor::initializeAppStart();

    // —— WPE WebKit 架构适配（须在 QApplication 构造前设置）——
    // X11 会话下 WPE 需要 EGL 平台集成；尊重用户已设值，Wayland 会话跳过。
    if (!qEnvironmentVariableIsSet("QT_XCB_GL_INTEGRATION")
            && qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY")) {
        qputenv("QT_XCB_GL_INTEGRATION", "xcb_egl");
        qCDebug(appLog) << "Set QT_XCB_GL_INTEGRATION=xcb_egl for WPE";
    }

    if (!QString(qgetenv("XDG_CURRENT_DESKTOP")).toLower().startsWith("deepin")) {
        qCDebug(appLog) << "XDG_CURRENT_DESKTOP not set to Deepin, setting environment variable";
        setenv("XDG_CURRENT_DESKTOP", "Deepin", 1);
    } else {
        qCDebug(appLog) << "XDG_CURRENT_DESKTOP already set to:" << qgetenv("XDG_CURRENT_DESKTOP");
    }
    qCDebug(appLog) << "XDG_CURRENT_DESKTOP set to:" << qgetenv("XDG_CURRENT_DESKTOP");
    QCoreApplication::setAttribute(Qt::AA_UseOpenGLES);
    // Qt Quick（QQuickView）与 Widgets 混用时建议共享 GL 上下文，须在
    // QApplication 构造前设置（Qt6 文档要求）。
    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
    qCDebug(appLog) << "Qt::AA_UseOpenGLES / AA_ShareOpenGLContexts attributes set";

    EditorApplication app(argc, argv);
    qCInfo(appLog) << "Application instance created, version:" << app.applicationVersion();
    // save theme
    // DApplicationSettings savetheme;

    // 需在App构造后初始化日志设置
    DLogManager::registerConsoleAppender();
    DLogManager::registerFileAppender();
    qCDebug(appLog) << "Log system initialized";
    // Parser input arguments.
    QCommandLineParser parser;
    const QCommandLineOption newWindowOption("w", "Open file in new window");
    const QCommandLineOption helpOption = parser.addHelpOption();
    parser.addOption(newWindowOption);
    parser.process(app);
    qCDebug(appLog) << "Command line arguments processed, positional args:" << parser.positionalArguments().size();

    qCInfo(appLog) << qPrintable(QString("App start, pid: %1, version: %2").arg(app.applicationPid()).arg(app.applicationVersion()));

    QStringList urls;
    QStringList arguments = parser.positionalArguments();
    qCDebug(appLog) << "Processing" << arguments.size() << "file arguments";

    for (const QString &path : arguments) {
        UrlInfo info(path);
        urls << info.url.toLocalFile();

        QFileInfo fileInfo(path);
        qCInfo(appLog) << qPrintable(QString("Open file, isFile: %1, suffix: %2, size: %3, permssion: %4").arg(fileInfo.isFile())
                              .arg(fileInfo.suffix()).arg(fileInfo.size()).arg(static_cast<int>(fileInfo.permissions())));
    }

    bool hasWindowFlag = parser.isSet(newWindowOption);
    qCDebug(appLog) << "New window flag set:" << hasWindowFlag;

    QDBusConnection dbus = QDBusConnection::sessionBus();
    // Start editor process if not found any editor use DBus.
    qCDebug(appLog) << "Attempting to register DBus service";
    if (dbus.registerService("com.deepin.Editor")) {
        qCInfo(appLog) << "DBus service registered successfully";
#ifdef DTKWIDGET_CLASS_DSizeMode
        qCDebug(appLog) << "DTKWIDGET_CLASS_DSizeMode defined, setting up size mode handler";
        // 不同模式下的基础字体像素大小不同，系统级别为 T6 的字体大小, 默认是 14px ；在紧凑模式下 T6 为 12px
        QObject::connect(DGuiApplicationHelper::instance(), &DGuiApplicationHelper::sizeModeChanged, []() {
            const int genericPixelSize = 14;
            const int genericPixelSizeCompact = 12;
            bool isCompact = DGuiApplicationHelper::isCompactMode();
            qCDebug(appLog) << "Size mode changed, compact mode:" << isCompact;
            DFontSizeManager::instance()->setFontGenericPixelSize(
                DGuiApplicationHelper::isCompactMode() ? genericPixelSizeCompact : genericPixelSize);
        });
#else
        qCDebug(appLog) << "DTKWIDGET_CLASS_DSizeMode not defined, skipping size mode handler";
#endif

        // 单例唯一创建点；D-Bus 转发进程走不到这里，不会实例化 StartManager
        StartManager *startManager = StartManager::create();

        //埋点记录启动数据
        QJsonObject objStartEvent{
            {"tid", Eventlogutils::StartUp},
            {"version", VERSION},
            {"mode", 1},
        };
        Eventlogutils::GetInstance()->writeLogs(objStartEvent);
        qCDebug(appLog) << "Startup event logged with version:" << VERSION;

        bool save_tab_before_close =
            Settings::instance()->settings->option("advance.startup.save_tab_before_close")->value().toBool();
        if (!save_tab_before_close && urls.isEmpty()) {
            qCDebug(appLog) << "No files to open and save_tab_before_close is false, creating window with blank tab";
            auto window = startManager->createWindow(true);
            window->addBlankTab();
        } else {
            if (hasWindowFlag) {
                qCDebug(appLog) << "Opening" << urls.size() << "files in new window";
                startManager->openFilesInWindow(urls);
            } else {
                qCDebug(appLog) << "Opening" << urls.size() << "files in current window";
                startManager->openFilesInTab(urls);
            }
        }
#if _ZPD_
        qCDebug(appLog) << "ZPD customization enabled, loading custom DLL";
        // 解析ZPD定制需求提供的库libzpdcallback.so
        Utils::loadCustomDLL();
#endif
        dbus.registerObject("/com/deepin/Editor", startManager, QDBusConnection::ExportScriptableSlots);
        qCDebug(appLog) << "DBus object registered at /com/deepin/Editor";

        PerformanceMonitor::initializeAppFinish();
        qCDebug(appLog) << "Entering main event loop";
        int ret = app.exec();
        // 事件循环已停止，在此显式释放单例；~EditorApplication 不再管理其生命周期
        qCDebug(appLog) << "Deleting StartManager instance on exit";
        delete StartManager::instance();
        return ret;
    }
    // Just send dbus message to exist editor process.
    else {
        qCInfo(appLog) << "Another editor instance detected, sending commands via DBus";
        QDBusInterface notification(
            "com.deepin.Editor", "/com/deepin/Editor", "com.deepin.Editor", QDBusConnection::sessionBus());

        QList<QVariant> args;
        args << urls;

        if (hasWindowFlag) {
            qCDebug(appLog) << "Calling openFilesInWindow via DBus with" << urls.size() << "files";
            notification.callWithArgumentList(QDBus::AutoDetect, "openFilesInWindow", args);
        } else {
            qCDebug(appLog) << "Calling openFilesInTab via DBus with" << urls.size() << "files";
            notification.callWithArgumentList(QDBus::AutoDetect, "openFilesInTab", args);
        }
    }

    qCDebug(appLog) << "Application exiting with code 0";
    return 0;
}
