// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

// wpewebview.h — WPE WebKit 网页视图（QtWebEngine 的平替，完全移除 WebEngine）。
//
// 架构（详见 docs 或 deepin-manual 迁移经验）：
//   WpeWebView(QWidget) ←→ 无源 QQuickView 场景
//   ←→ WPEQtView(libqtwpe, QQuickItem) ←→ WebKitWebView(系统 WPE 库)
//   JS 通道：真 QWebChannel + WpeWebChannelTransport，页面自带 qwebchannel.js
//   零改动（webchannel-shim.js 于 document start 注入）。
//
// 【编译顺序约定】本头文件刻意不包含任何 WPE/gio 头：WPEQtView.h 内部展开的
// gio 头把 signals 用作结构体字段名，与 Qt 的 #define signals 宏冲突；全部 WPE
// 头只出现在 wpewebview.cpp 文件首部。

#ifndef EDITOR_WEBKIT_WPEWEBVIEW_H
#define EDITOR_WEBKIT_WPEWEBVIEW_H

#include <QWidget>
#include <QWebChannel>
#include <QUrl>
#include <QColor>
#include <QString>
#include <QHash>
#include <functional>

class QQuickView;
class QKeyEvent;
class WPEQtView;
class WpeWebChannelTransport;

// 自定义 URI scheme 处理器：同步返回内容（qrc / 本地文件 / 内存）。
// url 为请求的完整 URI；成功时填充 mimeType 与 data，失败时填充 error。
using WpeSchemeHandler =
        std::function<bool(const QUrl &url, QByteArray *mimeType, QByteArray *data,
                           QString *error)>;

// WPE 侧页面门面（QObject 独立类，不依赖 QWebEnginePage）。
class WpeWebPage : public QObject {
    Q_OBJECT
public:
    explicit WpeWebPage(QObject *parent = nullptr);

    void runJavaScript(const QString &script,
                       const std::function<void(const QVariant &)> &callback = {});

    void setWebChannel(QWebChannel *channel);
    QWebChannel *webChannel() const { return m_channel; }

    void setBackgroundColor(const QColor &color);
    QColor backgroundColor() const { return m_background; }

    void setTransport(WpeWebChannelTransport *transport);

Q_SIGNALS:
    // 传输层未就绪时兜底转发（WpeWebView 接管，引擎已挂载则直发）
    void runJsRequested(const QString &script);

private:
    WpeWebChannelTransport *m_transport = nullptr;
    QWebChannel *m_channel = nullptr;
    QColor m_background;
};

// WPE 侧网页视图（QWidget 独立类，不依赖 QWebEngineView）。
class WpeWebView : public QWidget {
    Q_OBJECT
public:
    explicit WpeWebView(QWidget *parent = nullptr);
    ~WpeWebView() override;

    void load(const QUrl &url);
    void reload();
    void stop();

    WpeWebPage *page() const { return m_page; }
    QUrl url() const { return m_url; }

    // QWebChannel 接入传输桥（引擎未就绪时缓存，webViewCreated 后统一 connectTo）
    void setWebChannel(QWebChannel *channel);

    // 注册自定义 URI scheme（须在 load 之前调用；引擎就绪后生效）。
    // 同名重复注册时后者覆盖。
    void registerUriScheme(const QString &scheme, WpeSchemeHandler handler);

Q_SIGNALS:
    void urlChanged(const QUrl &url);
    void titleChanged(const QString &title);
    void loadProgress(int progress);
    void loadFinished(bool ok);

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private Q_SLOTS:
    void onWebViewCreated();
    void dispatchPendingLoad();

private:
    void ensureWpeReady();
    void installUriSchemes();

    bool m_ok = false;
    bool m_transportReady = false;
    bool m_channelConnected = false;
    bool m_schemesInstalled = false;
    QUrl m_url;                     // WebKitWebView 创建前缓存的待加载地址
    QQuickView *m_quick = nullptr;
    QWidget *m_container = nullptr;
    WPEQtView *m_wpeView = nullptr;
    WpeWebChannelTransport *m_transport = nullptr;
    QWebChannel *m_channel = nullptr;
    WpeWebPage *m_page = nullptr;
    QHash<QString, WpeSchemeHandler> m_schemeHandlers;
};

#endif   // EDITOR_WEBKIT_WPEWEBVIEW_H
