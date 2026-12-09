// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

// WpeWebChannelTransport 实现 —— 参照 deepin-voice-note / mail 的
// wpechanneltransport（全链路验证过的 dlopen 方案），协议为标准 QWebChannel
// （页面 web_dist 打包内含完整 qwebchannel.js）：
//   上行 script-message-received::editorChannel（2.54 直传 JSCValue）
//   下行 evaluate_javascript 调 window.__wpeMsgIn("<json>")
// 垫片 webchannel-shim.js 经 user script 在 document start 注入，
// 页面脚本执行前 window.qt.webChannelTransport 已就绪。

#include "wpewebchanneltransport.h"

#include <QFile>
#include <QIODevice>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QLoggingCategory>
#include <QMetaObject>
#include <QPointer>
#include <QScopedPointer>

#include <dlfcn.h>
#include <glib-object.h>
#include <glib.h>
// 注意：不能 include <gio/gio.h> —— 其 GDBus 头把 signals 用作结构体字段名，
// 与 Qt 的 #define signals 宏冲突。GAsyncReadyCallback/GAsyncResult/
// GCancellable 均以 void* 直通（voice-note 同法）。

Q_LOGGING_CATEGORY(wpeTransportLog, "org.deepin.editor.wpe.transport")

// WPE 类型前置声明（不 include WPE 头，指针全经 dlopen 符号使用）
typedef struct _JSCValue JSCValue;

namespace {

constexpr const char kChannelName[] = "editorChannel";
constexpr const char kShimResource[] = ":/webkit/webchannel-shim.js";

// dlopen 解析的 WPE 符号集（2.54.3 实测签名，参数/返回以 C 基本类型泛化）
struct WpeSymbols {
    void *handle = nullptr;
    bool ok = false;

    void *(*getUserContentManager)(void *) = nullptr;
    // 2.54 签名：register(manager, name, world_name)，world_name nullptr = 默认 world
    int (*registerScriptMessageHandler)(void *, const char *, const char *) = nullptr;
    void *(*userScriptNew)(const char *, int, int, const char *const *, const char *const *) = nullptr;
    void (*addScript)(void *, void *) = nullptr;
    void (*evaluateJavascript)(void *, const char *, long, const char *, const char *,
                               void *, void *, void *) = nullptr;
    void *(*finishEvaluateJavascript)(void *, void *, void **) = nullptr;
    void (*setBackgroundColor)(void *, void *) = nullptr;
    int (*jscValueIsString)(JSCValue *) = nullptr;
    char *(*jscValueToString)(JSCValue *) = nullptr;
    char *(*jscValueToJson)(JSCValue *, unsigned int) = nullptr;
    // file:// 页面 XMLHttpRequest 同源读 file 资源受 CORS 限制，需放开
    // file URL 访问（toManual/toSearchMd 均经 XHR 拉取数据）
    void *(*webViewGetSettings)(void *) = nullptr;
    void (*setAllowFileAccessFromFileUrls)(void *, int) = nullptr;
    void (*setAllowUniversalAccessFromFileUrls)(void *, int) = nullptr;
    void (*setUserAgent)(void *, const char *) = nullptr;
    bool fileAccess = false;
};

WpeSymbols &wpeSymbols()
{
    static WpeSymbols s;
    if (s.handle || s.ok) {
        return s;
    }

    if (qEnvironmentVariableIsSet("EDITOR_WPE_ATTACH_NO_DL")) {
        qCWarning(wpeTransportLog) << "[wpe-transport] dlopen skipped (EDITOR_WPE_ATTACH_NO_DL)";
        return s;
    }
    s.handle = dlopen("libWPEWebKit-2.0.so.1", RTLD_NOW | RTLD_GLOBAL);
    if (!s.handle) {
        qCWarning(wpeTransportLog) << "[wpe-transport] libWPEWebKit not loadable:" << dlerror();
        return s;
    }

    const auto sym = [&s](const char *name) {
        void *fn = dlsym(s.handle, name);
        if (!fn) {
            qCWarning(wpeTransportLog) << "[wpe-transport] missing symbol:" << name;
        }
        return fn;
    };
    s.getUserContentManager = reinterpret_cast<decltype(s.getUserContentManager)>(
        sym("webkit_web_view_get_user_content_manager"));
    s.registerScriptMessageHandler = reinterpret_cast<decltype(s.registerScriptMessageHandler)>(
        sym("webkit_user_content_manager_register_script_message_handler"));
    s.userScriptNew = reinterpret_cast<decltype(s.userScriptNew)>(
        sym("webkit_user_script_new"));
    s.addScript = reinterpret_cast<decltype(s.addScript)>(
        sym("webkit_user_content_manager_add_script"));
    s.evaluateJavascript = reinterpret_cast<decltype(s.evaluateJavascript)>(
        sym("webkit_web_view_evaluate_javascript"));
    s.finishEvaluateJavascript = reinterpret_cast<decltype(s.finishEvaluateJavascript)>(
        sym("webkit_web_view_evaluate_javascript_finish"));
    s.setBackgroundColor = reinterpret_cast<decltype(s.setBackgroundColor)>(
        sym("webkit_web_view_set_background_color"));
    s.jscValueIsString = reinterpret_cast<decltype(s.jscValueIsString)>(sym("jsc_value_is_string"));
    s.jscValueToString = reinterpret_cast<decltype(s.jscValueToString)>(sym("jsc_value_to_string"));
    s.jscValueToJson = reinterpret_cast<decltype(s.jscValueToJson)>(sym("jsc_value_to_json"));
    s.webViewGetSettings = reinterpret_cast<decltype(s.webViewGetSettings)>(
        sym("webkit_web_view_get_settings"));
    s.setAllowFileAccessFromFileUrls = reinterpret_cast<decltype(s.setAllowFileAccessFromFileUrls)>(
        sym("webkit_settings_set_allow_file_access_from_file_urls"));
    s.setAllowUniversalAccessFromFileUrls = reinterpret_cast<decltype(s.setAllowUniversalAccessFromFileUrls)>(
        sym("webkit_settings_set_allow_universal_access_from_file_urls"));
    s.setUserAgent = reinterpret_cast<decltype(s.setUserAgent)>(sym("webkit_settings_set_user_agent"));
    s.fileAccess = s.webViewGetSettings && s.setAllowFileAccessFromFileUrls
                   && s.setAllowUniversalAccessFromFileUrls;

    // 传输通道必需：content manager + handler 注册 + evaluate + JSC 字符串
    s.ok = s.getUserContentManager && s.registerScriptMessageHandler
           && s.evaluateJavascript && s.jscValueIsString && s.jscValueToString;
    const bool evalCb = s.finishEvaluateJavascript && s.jscValueToJson;   // runJavaScript 带回调
    const bool shim = s.userScriptNew && s.addScript;                     // 垫片注入
    const bool bg = s.setBackgroundColor;                                 // 页面底色
    if (!s.ok) {
        dlclose(s.handle);
        s.handle = nullptr;
        return s;
    }
    qCInfo(wpeTransportLog) << "[wpe-transport] symbols resolved, evalCb:" << evalCb
                            << "shimInject:" << shim << "backgroundColor:" << bg
                            << "fileAccess:" << s.fileAccess;
    return s;
}

// JSON 字符串 → JS 字符串字面量（转义引号、反斜杠与控制字符）
QString jsStringLiteral(const QString &s)
{
    QString out;
    out.reserve(s.size() + 2);
    out += QLatin1Char('"');
    for (const QChar c : s) {
        const char16_t u = c.unicode();
        switch (u) {
        case char16_t(u'"'): out += QLatin1String("\\\""); break;
        case char16_t(u'\\'): out += QLatin1String("\\\\"); break;
        case char16_t(u'\n'): out += QLatin1String("\\n"); break;
        case char16_t(u'\r'): out += QLatin1String("\\r"); break;
        case char16_t(u'\t'): out += QLatin1String("\\t"); break;
        default:
            if (u < 0x20) {
                out += QString::fromLatin1("\\u%1").arg(u, 4, 16, QLatin1Char('0'));
            } else {
                out += c;
            }
        }
    }
    out += QLatin1Char('"');
    return out;
}

// script-message-received::editorChannel 回调：提取 postMessage 字符串
// （2.54 下信号参数直接是 JSCValue*）
void editorChannelMessageCallback(void * /*manager*/, JSCValue *value, void *userData)
{
    auto *self = static_cast<WpeWebChannelTransport *>(userData);
    const WpeSymbols &sym = wpeSymbols();
    if (!sym.ok || !self) {
        return;
    }
    if (!value || !sym.jscValueIsString(value)) {
        qCWarning(wpeTransportLog) << "[wpe-transport] non-string message payload";
        return;
    }
    char *str = sym.jscValueToString(value);
    const QString json = QString::fromUtf8(str);
    g_free(str);

    // 回调与 Qt 主循环同线程；队列调用兜底防御
    QMetaObject::invokeMethod(self, "handleHostMessage", Qt::QueuedConnection,
                              Q_ARG(QString, json));
}

// evaluate_javascript 完成回调（GAsyncReadyCallback 以 void* 签名直通，
// 不引 gio 头 —— 见文件头说明）
struct PendingEval {
    QPointer<WpeWebChannelTransport> self;
    quint64 id;
};

void evaluateReadyCallback(void * /*source*/, void *result, void *userData)
{
    auto *pending = static_cast<PendingEval *>(userData);
    QScopedPointer<PendingEval> cleanup(pending);
    const WpeSymbols &sym = wpeSymbols();
    QVariant variant;
    if (sym.ok && sym.finishEvaluateJavascript && pending->self) {
        void *errorRaw = nullptr;
        void *jscRaw = sym.finishEvaluateJavascript(pending->self->webViewHandle(), result,
                                                    &errorRaw);
        auto *jscValue = static_cast<JSCValue *>(jscRaw);
        if (errorRaw) {
            auto *error = static_cast<GError *>(errorRaw);
            qCWarning(wpeTransportLog) << "[wpe-transport] eval failed:" << (error->message ? error->message : "");
            g_error_free(error);
        } else if (jscValue && sym.jscValueToJson) {
            char *json = sym.jscValueToJson(jscValue, 0);
            if (json) {
                const QJsonDocument doc = QJsonDocument::fromJson(QByteArray(json));
                // Qt6 的 toVariant() 只处理 object/array；标量文档（字符串/
                // 数字等）返回空 QVariant，需按字面量还原为字符串
                if (doc.isObject() || doc.isArray())
                    variant = doc.toVariant();
                else
                    variant = QString::fromUtf8(json);
                g_free(json);
            } else {
                qCWarning(wpeTransportLog) << "[wpe-transport] eval jscValueToJson returned null";
            }
        } else {
            qCWarning(wpeTransportLog) << "[wpe-transport] eval result missing";
        }
    }
    if (pending->self) {
        QMetaObject::invokeMethod(pending->self, "completeEval", Qt::QueuedConnection,
                                  Q_ARG(quint64, pending->id),
                                  Q_ARG(QVariant, variant));
    }
}

}   // namespace

WpeWebChannelTransport::WpeWebChannelTransport(QObject *parent)
    : QWebChannelAbstractTransport(parent)
{
    setObjectName("WpeWebChannelTransport");
}

WpeWebChannelTransport::~WpeWebChannelTransport()
{
    if (m_webView) {
        g_object_remove_weak_pointer(G_OBJECT(m_webView), reinterpret_cast<void **>(&m_webView));
        const WpeSymbols &sym = wpeSymbols();
        if (m_messageHandlerId && sym.ok) {
            void *manager = sym.getUserContentManager(m_webView);
            if (manager) {
                g_signal_handler_disconnect(manager, m_messageHandlerId);
            }
        }
        m_webView = nullptr;
    }
}

void WpeWebChannelTransport::attach(qulonglong webViewPtr)
{
    const WpeSymbols &sym = wpeSymbols();
    if (!sym.ok) {
        qCWarning(wpeTransportLog) << "[wpe-transport] attach skipped: WPE runtime unavailable";
        return;
    }
    if (m_attached) {
        qCInfo(wpeTransportLog) << "[wpe-transport] already attached, ignore re-attach";
        return;
    }
    if (webViewPtr == 0) {
        qCWarning(wpeTransportLog) << "[wpe-transport] attach with null webView pointer";
        return;
    }

    m_webView = reinterpret_cast<void *>(webViewPtr);
    void *manager = sym.getUserContentManager(m_webView);
    if (!manager) {
        qCWarning(wpeTransportLog) << "[wpe-transport] user content manager unavailable";
        m_webView = nullptr;
        return;
    }

    // 上行通道：register(manager, name, world_name)，world_name nullptr = 主 world
    const bool skipHandler = qEnvironmentVariableIsSet("DMAN_WPE_ATTACH_NO_HANDLER");
    const int registered = skipHandler ? 0 : sym.registerScriptMessageHandler(manager, kChannelName, nullptr);
    qCInfo(wpeTransportLog) << "[wpe-transport] register" << kChannelName << "handler:" << registered
                            << (skipHandler ? "(skipped)" : "");
    if (!skipHandler) {
        m_messageHandlerId = g_signal_connect_data(
            manager, "script-message-received::editorChannel",
            G_CALLBACK(editorChannelMessageCallback), this, nullptr, static_cast<GConnectFlags>(0));
    }

    // webchannel-shim.js 经 user script 在 document start 注入主 world：
    // 页面脚本（web_dist 内 qwebchannel.js）执行前 window.qt.webChannelTransport
    // 已就绪
    if (!qEnvironmentVariableIsSet("DMAN_WPE_ATTACH_NO_SCRIPT") && sym.userScriptNew && sym.addScript) {
        QFile shimFile(QString::fromLatin1(kShimResource));
        if (shimFile.open(QIODevice::ReadOnly)) {
            const QByteArray shim = shimFile.readAll();
            void *userScript = sym.userScriptNew(shim.constData(), 1 /*ALL_FRAMES*/,
                                                 0 /*DOC_START*/, nullptr, nullptr);
            if (userScript) {
                sym.addScript(manager, userScript);
                qCInfo(wpeTransportLog) << "[wpe-transport] shim user script injected, bytes:" << shim.size();
            }
        } else {
            qCWarning(wpeTransportLog) << "[wpe-transport] shim resource not found:" << kShimResource;
        }
    }

    // file:// 页面 XMLHttpRequest 读取 file 资源受 CORS 限制，需放开 file URL
    // 访问；同时设 Chrome 标记 UA（WPE 默认 UA 无 Chrome 词条，部分前端特性
    // 检测依赖它）
    if (sym.webViewGetSettings) {
        void *settings = sym.webViewGetSettings(m_webView);
        if (settings) {
            if (sym.fileAccess) {
                sym.setAllowFileAccessFromFileUrls(settings, 1);
                sym.setAllowUniversalAccessFromFileUrls(settings, 1);
                qCInfo(wpeTransportLog) << "[wpe-transport] file URL access enabled for XHR";
            }
            if (sym.setUserAgent) {
                const QByteArray ua = "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/605.1.15 "
                                      "(KHTML, like Gecko) Chrome/108.0.0.0 Safari/605.1.15";
                sym.setUserAgent(settings, ua.constData());
                qCInfo(wpeTransportLog) << "[wpe-transport] user agent set (Chrome-tagged)";
            }
        }
    } else {
        qCWarning(wpeTransportLog) << "[wpe-transport] settings symbols missing, XHR may fail";
    }

    // 视图销毁时悬空指针保护：WebKitWebView 析构时把 m_webView 置空
    g_object_add_weak_pointer(G_OBJECT(m_webView), reinterpret_cast<void **>(&m_webView));

    m_attached = true;
    qCInfo(wpeTransportLog) << "[wpe-transport] attached to WebKitWebView";
}

void WpeWebChannelTransport::sendMessage(const QJsonObject &message)
{
    if (!isAttached()) {
        qCWarning(wpeTransportLog) << "[wpe-transport] drop downlink (view gone):"
                                   << QJsonDocument(message).toJson(QJsonDocument::Compact).left(80);
        return;
    }
    const QString json = QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact));
    qCDebug(wpeTransportLog) << "[wpe-transport] downlink:" << json.left(160);
    evaluateScript(QStringLiteral("window.__wpeMsgIn && window.__wpeMsgIn(%1)").arg(jsStringLiteral(json)));
}

void WpeWebChannelTransport::evaluateScriptWithCallback(
    const QString &script, const std::function<void(const QVariant &)> &callback)
{
    const WpeSymbols &sym = wpeSymbols();
    if (!sym.ok || !isAttached() || !sym.finishEvaluateJavascript || !sym.jscValueToJson) {
        if (callback) {
            callback(QVariant());
        }
        return;
    }
    const quint64 id = m_nextEvalId++;
    if (callback) {
        m_pendingEval.insert(id, std::move(callback));
    }
    auto *pending = new PendingEval { QPointer<WpeWebChannelTransport>(this), id };
    const QByteArray utf8 = script.toUtf8();
    // length 必须传实际字节数（WPE 2.54 实现不处理 -1）
    sym.evaluateJavascript(m_webView, utf8.constData(), utf8.size(),
                           nullptr, "editor-wpe", nullptr,
                           reinterpret_cast<void *>(evaluateReadyCallback), pending);
}

void WpeWebChannelTransport::evaluateScript(const QString &script)
{
    const WpeSymbols &sym = wpeSymbols();
    if (!sym.ok || !isAttached()) {
        return;
    }
    // fire-and-forget：结果无需回传（页面回告走 postMessage）
    const QByteArray utf8 = script.toUtf8();
    sym.evaluateJavascript(m_webView, utf8.constData(), utf8.size(),
                           nullptr, "editor-wpe", nullptr, nullptr, nullptr);
}

void WpeWebChannelTransport::setBackgroundColor(const QColor &color)
{
    const WpeSymbols &sym = wpeSymbols();
    if (!sym.ok || !isAttached() || !sym.setBackgroundColor || !color.isValid()) {
        return;
    }
    // WebKitColor { gdouble red, green, blue, alpha }（WebKitColor.h 布局）
    struct WpeColor {
        double r;
        double g;
        double b;
        double a;
    } col { color.redF(), color.greenF(), color.blueF(), color.alphaF() };
    sym.setBackgroundColor(m_webView, &col);
    qCDebug(wpeTransportLog) << "[wpe-transport] background color set:" << color.name();
}

void WpeWebChannelTransport::handleHostMessage(const QString &json)
{
    qCDebug(wpeTransportLog) << "[wpe-transport] uplink:" << json.left(120);
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8(), &err);
    if (!doc.isObject()) {
        qCWarning(wpeTransportLog) << "[wpe-transport] invalid uplink message:" << err.errorString();
        return;
    }
    // 垫片选区上报（{type:"editorSelection"}）分流：不进 QWebChannel 主循环
    const QJsonObject obj = doc.object();
    if (obj.value(QStringLiteral("type")).toString() == QStringLiteral("editorSelection")) {
        Q_EMIT selectionTextReceived(obj.value(QStringLiteral("text")).toString());
        return;
    }
    // 标准 QWebChannel 协议消息交给 QWebChannel 主循环（connectTo 已连接本信号）
    Q_EMIT messageReceived(obj, this);
}

void WpeWebChannelTransport::completeEval(quint64 id, const QVariant &result)
{
    const auto cb = m_pendingEval.take(id);
    if (cb) {
        cb(result);
    }
}
