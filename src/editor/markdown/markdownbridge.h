// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef MARKDOWNBRIDGE_H
#define MARKDOWNBRIDGE_H

#include <QObject>

//
// MarkdownBridge —— 暴露给 JS 的 WebChannel 桥接对象
//
// 协议（与 web/bridge.js 一一对应）：
//   JS → C++（槽）:onReady / onContentChanged / onScrollLine / onOpenLink
//   C++ → JS（信号）:setMarkdownRequested / setModeRequested /
//                    applyThemeRequested / setLayoutRequested / scrollToLineRequested /
//                    searchHighlightRequested
//
// 阶段一（只读预览）：仅 onReady / setMarkdownRequested / applyThemeRequested /
//                    setLayoutRequested / scrollToLineRequested 实际使用；
//                    onContentChanged / setModeRequested 接口先到位，
//                    阶段二（WYSIWYG 编辑）启用，本期实现为转发信号但上层不连接。
//                    onOpenLink 由 JS 点击拦截调用（外部链接转系统浏览器）。
// 滚动同步为 VS Code 式行号协议：line 为 0 基源码行号（顶部可见行，可带小数）。
//
class MarkdownBridge : public QObject
{
    Q_OBJECT
    // JS 侧 UI 文案（QWebChannel 会把 Q_PROPERTY 同步到 bridge.<name>）：
    // 翻译走 Qt linguist，语言切换后经 retranslate 槽更新（JS 侧收到 propertyChanged 信号）
    Q_PROPERTY(QString collapseTooltip READ collapseTooltip NOTIFY retranslated)
    Q_PROPERTY(QString expandTooltip READ expandTooltip NOTIFY retranslated)
    Q_PROPERTY(QString copyTooltip READ copyTooltip NOTIFY retranslated)
    Q_PROPERTY(QString expandText READ expandText NOTIFY retranslated)
    Q_PROPERTY(QString collapsedLinesText READ collapsedLinesText NOTIFY retranslated)
public:
    explicit MarkdownBridge(QObject *parent = nullptr) : QObject(parent) {}

    QString collapseTooltip() const { return tr("Collapse code block"); }
    QString expandTooltip() const { return tr("Expand code block"); }
    QString copyTooltip() const { return tr("Copy code"); }
    QString expandText() const { return tr("Expand"); }
    // %1 为行数；JS 侧 String.prototype.replace("%1", n) 填充
    QString collapsedLinesText() const { return tr("%1 line(s) of code collapsed"); }
    // 加载指示器文案：显示于 QWebChannel 就绪之前，不经属性同步，由 MarkdownView 的
    // 页面起始脚本在页面脚本执行前写入（MarkdownView::pageStartScript）
    QString loadingText() const { return tr("Loading..."); }

public slots:
    // JS → C++
    void onReady() { emit ready(); }
    void onContentChanged(const QString &md) { emit contentChanged(md); }
    void onScrollLine(double line) { emit scrollLineChanged(line); }
    void onOpenLink(const QString &url) { emit openLinkRequested(url); }

    // 语言切换后由宿主调用：NOTIFY 信号触发 JS 侧全部属性重取
    void retranslate() { emit retranslated(); }

signals:
    // C++ → JS（JS 端 bridge.{signal}.connect(function(...){...}) 接收）
    void ready();
    void contentChanged(const QString &md);
    void scrollLineChanged(double line);
    void openLinkRequested(const QString &url);
    void retranslated();

    void setMarkdownRequested(const QString &md);
    void setModeRequested(bool editable);
    void applyThemeRequested(const QString &jsonColors, bool isDark);
    void setLayoutRequested(int maxW, bool center);
    void scrollToLineRequested(double line);
    // 搜索高亮：keyword 为空表示清除；currentIndex 为当前命中在全文匹配中的序号
    //（0 起，-1 表示无当前命中），JS 侧据此区分"全部命中/当前命中"两级配色
    void searchHighlightRequested(const QString &keyword, int currentIndex, bool caseSensitive);
};

#endif // MARKDOWNBRIDGE_H
