// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

// bridge.js —— QWebChannel 双向通信胶水
//
// 协议（与 C++ MarkdownBridge 一一对应）：
//   C++ → JS：bridge.{signal}.connect(fn)
//   JS → C++：bridge.onReady/onContentChanged/onScrollLine/onOpenLink(...)
//
// 提供 setupBridge(handlers) 供 main.js 调用，在 QWebChannel 就绪后连接信号。

let bridgeReady = false;
let pendingHandlers = null;
const readyWaiters = [];

function initChannel() {
    if (typeof QWebChannel === "undefined") {
        // WebChannel 未注入（非 QWebEngine 宿主，如本地浏览器调试），降级
        console.warn("QWebChannel unavailable; running in standalone mode");
        if (pendingHandlers) pendingHandlers.standalone && pendingHandlers.standalone();
        return;
    }
    // eslint-disable-next-line no-undef
    new QWebChannel(qt.webChannelTransport, function (channel) {
        window.bridge = channel.objects.bridge;
        bridgeReady = true;
        if (pendingHandlers) wireSignals(pendingHandlers);
        // 握手回复要等主线程空闲才能处理，通常落在 Milkdown 启动之后；
        // 调用方可 await 本 Promise 精确等到就绪，不必定时轮询
        readyWaiters.splice(0).forEach(function (resolve) { resolve(); });
    });
}

function wireSignals(h) {
    const b = window.bridge;
    if (!b) return;
    b.setMarkdownRequested.connect(function (md) { h.onSetMarkdown(md); });
    b.setModeRequested.connect(function (editable) { h.onSetMode(editable); });
    b.applyThemeRequested.connect(function (json, isDark) { h.onApplyTheme(json, isDark); });
    b.setLayoutRequested.connect(function (maxW, center) { h.onSetLayout(maxW, center); });
    b.scrollToLineRequested.connect(function (line) { h.onScrollToLine(line); });
    b.searchHighlightRequested.connect(function (keyword, currentIndex, caseSensitive) {
        h.onSearchHighlight(keyword, currentIndex, caseSensitive);
    });
    // 语言切换：C++ 侧 Q_PROPERTY 文案更新后触发，重刷已渲染 DOM
    if (h.onRetranslate && b.retranslated) {
        b.retranslated.connect(function () { h.onRetranslate(); });
    }
}

// 供 main.js 调用：注册 C++→JS 信号处理器
export function setupBridge(handlers) {
    pendingHandlers = handlers;
    if (bridgeReady) wireSignals(handlers);
}

// QWebChannel 握手完成（window.bridge 可用）时 resolve；已就绪则立即 resolve
export function whenBridgeReady() {
    if (bridgeReady) return Promise.resolve();
    return new Promise(function (resolve) { readyWaiters.push(resolve); });
}

initChannel();
