// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

// WpeWebChannelTransport — WPE WebKit 与真 QWebChannel 之间的传输桥
// （每视图一个实例，由 WpeWebView 持有）。
//
// 下行：QWebChannel → sendMessage → webkit_web_view_evaluate_javascript
//       调用 window.__wpeMsgIn("<json>")（webchannel-shim.js 于 document start
//       注入，主 world）。
// 上行：页面 window.webkit.messageHandlers.editorChannel.postMessage("<json>")
//       → script-message-received::editorChannel → messageReceived（QWebChannel）；
//       {type:"editorSelection"} 为垫片选区上报 → selectionTextReceived 信号。
// 另承接：runJavaScript 带回调（evaluate_javascript + GAsyncReadyCallback）、
//         页面底色（webkit_web_view_set_background_color）。
//
// C++ 侧不链接 libWPEWebKit：全部符号经 dlopen("libWPEWebKit-2.0.so.1",
// RTLD_NOW|RTLD_GLOBAL) 运行时解析；JSC 符号来自引擎库依赖闭包。库缺失或
// 未 attach 时静默降级（丢弃消息 + 警告日志），不崩溃。
// glib/gobject 头不含 gio 的 signals 字段名冲突，可在 Qt 头之后包含；
// gio/gio.h 仍禁止在任何 Qt TU 中出现（见 wpewebview.cpp 文件头说明）。

#ifndef EDITOR_WEBKIT_WPEWEBCHANNELTRANSPORT_H
#define EDITOR_WEBKIT_WPEWEBCHANNELTRANSPORT_H

#include <QColor>
#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QVariant>
#include <QWebChannelAbstractTransport>
#include <functional>

class WpeWebChannelTransport : public QWebChannelAbstractTransport {
    Q_OBJECT
public:
    explicit WpeWebChannelTransport(QObject *parent = nullptr);
    ~WpeWebChannelTransport() override;

    // QWebChannel 下行消息：evaluate 调 window.__wpeMsgIn(json)
    void sendMessage(const QJsonObject &message) override;

    // 由 WpeWebView 在 webViewCreated 后调用（WebKitWebView* → qulonglong）
    Q_INVOKABLE void attach(qulonglong webViewPtr);
    bool isAttached() const { return m_attached && m_webView != nullptr; }
    void *webViewHandle() const { return m_webView; }

    // runJavaScript 带回调：evaluate_javascript + 完成回调回传 QVariant
    void evaluateScriptWithCallback(const QString &script,
                                    const std::function<void(const QVariant &)> &callback);
    // 页面底色（webkit_web_view_set_background_color，dlopen 解析）
    void setBackgroundColor(const QColor &color);

Q_SIGNALS:
    // 页面选区变化（垫片 selectionchange 上报；WpeWebView 缓存并转发为
    // 原 WebEngine 的 selectionChanged 兼容信号）
    void selectionTextReceived(const QString &text);

private slots:
    void handleHostMessage(const QString &json);
    void completeEval(quint64 id, const QVariant &result);

private:
    void evaluateScript(const QString &script);

    bool m_attached = false;
    void *m_webView = nullptr;               // WebKitWebView*（弱指针保护）
    unsigned long m_messageHandlerId = 0;    // script-message-received::editorChannel
    quint64 m_nextEvalId = 1;
    QHash<quint64, std::function<void(const QVariant &)>> m_pendingEval;
};

#endif   // EDITOR_WEBKIT_WPEWEBCHANNELTRANSPORT_H
