// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

// wpewebview.cpp — WPE WebKit 网页视图实现（QtWebEngine 的平替）。
//
// 重要：WPEQtView.h / WebKit 头内部会展开 glib/gio 头，其结构体字段名 signals
// 与 Qt 的 #define signals 宏冲突 —— 本文件必须把 WPE/gio 头放在所有 Qt 头之前
// include（glib 先完整展开，Qt 宏不再作用于已完成的 C 头文件）。

#include <gio/gio.h>
#include <wpe/WPEQtView.h>
#include <wpe/WPEQtViewLoadRequest.h>
#include <wpe/webkit.h>

#include "wpewebchanneltransport.h"
#include "wpewebview.h"

#include <QCoreApplication>
#include <QDir>
#include <QSet>
#include <QEvent>
#include <QFile>
#include <QLoggingCategory>
#include <QMimeDatabase>
#include <QPointer>
#include <QQuickView>
#include <QTimer>
#include <QVBoxLayout>
#include <QWebChannel>

Q_LOGGING_CATEGORY(wpeViewLog, "org.deepin.editor.wpe.view")

namespace {

// scheme 处理器是 WebKitWebContext 级别的全局回调，上下文生命周期长于视图；
// 用进程级注册表保存处理器，避免视图销毁后回调访问悬空指针。
QHash<QString, WpeSchemeHandler> &schemeRegistry()
{
    static auto *registry = new QHash<QString, WpeSchemeHandler>;
    return *registry;
}

// WebKitWebContext 是进程级单例：多个视图共享同一上下文，scheme 只能注册一次。
QSet<QString> &registeredSchemes()
{
    static QSet<QString> schemes;
    return schemes;
}

void replyError(WebKitURISchemeRequest *request, int code, const QString &reason)
{
    GError *error = g_error_new_literal(g_quark_from_static_string("wpe-scheme-error"),
                                       code, reason.toUtf8().constData());
    webkit_uri_scheme_request_finish_error(request, error);
    g_error_free(error);
}

void uriSchemeRequestCallback(WebKitURISchemeRequest *request, gpointer /*userData*/)
{
    const char *uriRaw = webkit_uri_scheme_request_get_uri(request);
    const QUrl url = QUrl::fromEncoded(QByteArray(uriRaw));

    const auto it = schemeRegistry().constFind(url.scheme());
    if (it == schemeRegistry().constEnd()) {
        replyError(request, 404, QStringLiteral("no handler for scheme %1").arg(url.scheme()));
        return;
    }

    QByteArray mimeType;
    QByteArray data;
    QString error;
    if (!it.value()(url, &mimeType, &data, &error)) {
        replyError(request, 404, error.isEmpty() ? QStringLiteral("request failed") : error);
        return;
    }

    GInputStream *stream = nullptr;
    if (data.isEmpty()) {
        stream = g_memory_input_stream_new();
    } else {
        gpointer copy = g_memdup2(data.constData(), static_cast<gsize>(data.size()));
        stream = g_memory_input_stream_new_from_data(copy, data.size(), g_free);
    }
    webkit_uri_scheme_request_finish(request, stream, data.size(),
                                    mimeType.isEmpty() ? "application/octet-stream"
                                                       : mimeType.constData());
    g_object_unref(stream);
}

}  // namespace

//////////////////////////////////////////////////////////////////////////////
// WpeWebPage
//////////////////////////////////////////////////////////////////////////////

WpeWebPage::WpeWebPage(QObject *parent)
    : QObject(parent)
{
    setObjectName("WpeWebPage");
}

void WpeWebPage::runJavaScript(const QString &script,
                               const std::function<void(const QVariant &)> &callback)
{
    if (m_transport) {
        m_transport->evaluateScriptWithCallback(script, callback);
        return;
    }
    Q_UNUSED(callback)
    Q_EMIT runJsRequested(script);
}

void WpeWebPage::setWebChannel(QWebChannel *channel)
{
    // QWebChannel 的 connectTo 由 WpeWebView 在传输层就绪后统一执行
    m_channel = channel;
}

void WpeWebPage::setBackgroundColor(const QColor &color)
{
    m_background = color;
    if (m_transport && color.isValid()) {
        m_transport->setBackgroundColor(color);
    }
}

void WpeWebPage::setTransport(WpeWebChannelTransport *transport)
{
    m_transport = transport;
}

//////////////////////////////////////////////////////////////////////////////
// WpeWebView
//////////////////////////////////////////////////////////////////////////////

WpeWebView::WpeWebView(QWidget *parent)
    : QWidget(parent)
{
    // 仅创建逻辑页面；QQuickView/WPE 引擎惰性创建于首次 load()，
    // 保证测试环境（无显示/无 WPE）可安全实例化。
    m_page = new WpeWebPage(this);
    connect(m_page, &WpeWebPage::runJsRequested, this, [this](const QString &script) {
        if (m_wpeView) {
            m_wpeView->runJavaScript(script);
        }
    });
}

WpeWebView::~WpeWebView()
{
    m_transport = nullptr;
    if (m_quick) {
        m_quick->close();
        m_quick = nullptr;
    }
}

void WpeWebView::load(const QUrl &url)
{
    m_url = url;
    ensureWpeReady();
    if (m_transportReady) {
        m_wpeView->setUrl(url);
    }
    // 引擎/传输层未就绪：m_url 即挂起请求，onWebViewCreated 后统一派发
}

void WpeWebView::reload()
{
    if (m_wpeView) {
        m_wpeView->reload();
    }
}

void WpeWebView::stop()
{
    if (m_wpeView) {
        m_wpeView->stop();
    }
}

void WpeWebView::setWebChannel(QWebChannel *channel)
{
    m_channel = channel;
    if (m_transport && channel && !m_channelConnected) {
        channel->connectTo(m_transport);
        m_channelConnected = true;
    }
}

void WpeWebView::registerUriScheme(const QString &scheme, WpeSchemeHandler handler)
{
    const QString key = scheme.toLower();
    m_schemeHandlers.insert(key, handler);
    if (m_schemesInstalled && m_wpeView && m_wpeView->webView()) {
        installUriSchemes();
    }
}

void WpeWebView::keyPressEvent(QKeyEvent *event)
{
    if (m_wpeView) {
        QCoreApplication::sendEvent(m_wpeView, event);
        if (event->isAccepted()) {
            return;
        }
    }
    QWidget::keyPressEvent(event);
}

void WpeWebView::keyReleaseEvent(QKeyEvent *event)
{
    if (m_wpeView) {
        QCoreApplication::sendEvent(m_wpeView, event);
        if (event->isAccepted()) {
            return;
        }
    }
    QWidget::keyReleaseEvent(event);
}

bool WpeWebView::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_container && event) {
        if (event->type() == QEvent::FocusIn) {
            // 宿主 widget 焦点同步给 Quick 场景内的 WPEQtView 项
            if (m_wpeView) {
                m_wpeView->forceActiveFocus();
            }
        } else if (event->type() == QEvent::Resize && m_wpeView) {
            // 容器尺寸变化（布局完成/窗口缩放）同步给 Quick 项
            const QSize sz = m_container->size();
            m_wpeView->setSize(QSizeF(qMax(1, sz.width()), qMax(1, sz.height())));
        }
    }
    return QWidget::eventFilter(watched, event);
}

void WpeWebView::ensureWpeReady()
{
    if (m_ok) {
        return;
    }
    m_ok = true;

    qCDebug(wpeViewLog) << "creating WPE quick view";

    m_quick = new QQuickView;
    m_quick->setResizeMode(QQuickView::SizeRootObjectToView);

    m_container = QWidget::createWindowContainer(m_quick, this);
    m_container->setFocusPolicy(Qt::StrongFocus);
    m_container->setMinimumSize(1, 1);
    m_container->installEventFilter(this);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_container);
    setLayout(layout);
    setFocusProxy(m_container);

    m_wpeView = new WPEQtView(m_quick->contentItem());
    m_wpeView->setX(0);
    m_wpeView->setY(0);
    // 宿主此刻可能还未完成布局（高度可能为 0），WPEQtView 会拒绝无效尺寸；
    // 后续由容器 Resize 事件与 width/heightChanged 同步真实尺寸。
    m_wpeView->setSize(QSizeF(qMax(1, m_quick->width()), qMax(1, m_quick->height())));

    // WPEQtView 只在 windowChanged 时调用 configureWindow()（内部才会设置
    // surface 类型并挂接 sceneGraphInitialized → createWebView）。本项创建时父
    // contentItem 已在窗口内，不会再收到 windowChanged，必须显式触发一次。
    QMetaObject::invokeMethod(m_wpeView, "configureWindow", Qt::DirectConnection);

    // 兜底：实测排队到 createWebView 的调用仍可能不派发。场景图就绪后若
    // WebKitWebView 仍为空，主动按名字投递私有槽。
    connect(m_quick, &QQuickWindow::sceneGraphInitialized, this, [this]() {
        QMetaObject::invokeMethod(this, [this]() {
            if (m_wpeView && !m_wpeView->webView()) {
                QMetaObject::invokeMethod(m_wpeView, "createWebView", Qt::QueuedConnection);
            }
        }, Qt::QueuedConnection);
    });

    // 宿主窗口尺寸同步给 WPEQtView 项
    connect(m_quick, &QQuickView::widthChanged, this, [this](int w) {
        if (m_wpeView) {
            m_wpeView->setWidth(w);
        }
    });
    connect(m_quick, &QQuickView::heightChanged, this, [this](int h) {
        if (m_wpeView) {
            m_wpeView->setHeight(h);
        }
    });

    connect(m_wpeView, &WPEQtView::urlChanged, this, [this]() {
        m_url = m_wpeView->url();
        Q_EMIT urlChanged(m_url);
    });
    connect(m_wpeView, &WPEQtView::titleChanged, this, [this]() {
        Q_EMIT titleChanged(m_wpeView->title());
    });
    connect(m_wpeView, &WPEQtView::loadProgressChanged, this, [this]() {
        Q_EMIT loadProgress(m_wpeView->loadProgress());
    });
    connect(m_wpeView, &WPEQtView::loadingChanged, this, [this](WPEQtViewLoadRequest *request) {
        if (!request) {
            return;
        }
        const WPEQtView::LoadStatus status = request->status();
        if (status == WPEQtView::LoadSucceededStatus || status == WPEQtView::LoadFailedStatus) {
            const bool ok = status == WPEQtView::LoadSucceededStatus;
            qCDebug(wpeViewLog) << "load finished:" << ok << request->errorString();
            Q_EMIT loadFinished(ok);
        }
    });

    // WebKitWebView 创建完成（可能晚于本函数返回）：attach 传输层
    connect(m_wpeView, &WPEQtView::webViewCreated, this, &WpeWebView::onWebViewCreated,
            Qt::QueuedConnection);
}

void WpeWebView::installUriSchemes()
{
    if (!m_wpeView || !m_wpeView->webView()) {
        return;
    }
    WebKitWebView *webView = m_wpeView->webView();
    WebKitWebContext *context = webkit_web_view_get_context(webView);
    if (!context) {
        return;
    }
    WebKitSecurityManager *security = webkit_web_context_get_security_manager(context);

    for (auto it = m_schemeHandlers.constBegin(); it != m_schemeHandlers.constEnd(); ++it) {
        if (registeredSchemes().contains(it.key())) {
            // 其它视图已注册：只更新处理器（注册表为进程级）
            schemeRegistry().insert(it.key(), it.value());
            continue;
        }
        const QByteArray scheme = it.key().toLatin1();
        schemeRegistry().insert(it.key(), it.value());
        webkit_web_context_register_uri_scheme(context, scheme.constData(),
                                              uriSchemeRequestCallback, this, nullptr);
        // 自定义 scheme 视为安全来源并允许跨源，否则安全页面会被阻止加载
        // 自定义 scheme 的子资源（脚本/样式/图片）。
        if (security) {
            webkit_security_manager_register_uri_scheme_as_secure(security, scheme.constData());
            webkit_security_manager_register_uri_scheme_as_cors_enabled(security,
                                                                        scheme.constData());
        }
        registeredSchemes().insert(it.key());
        qCDebug(wpeViewLog) << "registered uri scheme:" << it.key();
    }
    m_schemesInstalled = true;
}

void WpeWebView::onWebViewCreated()
{
    if (!m_wpeView || m_transport) {
        return;
    }

    qCDebug(wpeViewLog) << "webview created, attaching transport";

    m_transport = new WpeWebChannelTransport(this);
    m_transport->attach(reinterpret_cast<qulonglong>(m_wpeView->webView()));
    m_page->setTransport(m_transport);

    // 业务侧通过 page()->setWebChannel() 下发通道，视图侧需回取
    QWebChannel *channel = m_channel ? m_channel : m_page->webChannel();
    if (channel && !m_channelConnected) {
        channel->connectTo(m_transport);
        m_channel = channel;
        m_channelConnected = true;
    }

    if (m_page->backgroundColor().isValid()) {
        m_transport->setBackgroundColor(m_page->backgroundColor());
    }

    installUriSchemes();

    m_transportReady = true;
    QTimer::singleShot(0, this, &WpeWebView::dispatchPendingLoad);
}

void WpeWebView::dispatchPendingLoad()
{
    if (!m_transport || !m_transport->isAttached()) {
        return;
    }
    if (m_url.isValid()) {
        m_wpeView->setUrl(m_url);
    }
}
