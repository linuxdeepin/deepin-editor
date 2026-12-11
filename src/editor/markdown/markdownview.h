// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef MARKDOWNVIEW_H
#define MARKDOWNVIEW_H

#include "imarkdownrenderer.h"
#include "markdownbridge.h"

#include <QWebEngineView>
#include <QWebChannel>
#include <QColor>

//
// MarkdownView —— 渲染服务层
//
// 封装 QWebEngineView + Milkdown 内核，对上层只暴露"塞文本/取文本/主题/滚动"接口（IMarkdownRenderer）。
// 参考实现：uos-ai markdownEditor（Milkdown 7.x + KaTeX + remark-math）。
//
// 构造分离：构造函数只创建 bridge 并连接信号；init() 才 load qrc 页面 + 注册 WebChannel。
//   生产：构造后先 applyTheme 再 init()。页面加载阶段（bridge 就绪前）的底色、深浅色与
//        加载文案由页面起始脚本在页面脚本执行前写入，脚本内容取自 init() 之前已缓存的主题；
//        先 init 后 applyTheme 不出错，只是首次加载沿用页面默认的浅色底。
//   测试：构造但不 init()，可在不启动 WebEngine 渲染的前提下验证转发逻辑。
//
// 阶段一（本期）：readOnly 预览。Editable / contentChanged 为阶段二（WYSIWYG 编辑）预留，
//                接口先到位，本期上层不连接。
//
class MarkdownView : public QWebEngineView, public IMarkdownRenderer
{
    Q_OBJECT
public:
    enum Mode { ReadOnly = 0, Editable = 1 };
    Q_ENUM(Mode)

    explicit MarkdownView(QWidget *parent = nullptr);
    ~MarkdownView() override;

    // 加载 qrc 页面 + 注册 WebChannel（生产调用；测试跳过）
    void init();

    // 仅供测试/上层访问内部 bridge（信号监听）
    MarkdownBridge *bridge() const { return m_bridge; }

    // 页面起始脚本源码（纯函数，供测试）：在页面脚本执行前把缓存主题（CSS 变量 + data-theme）
    // 与加载文案写入 <html>。themeJson 为空表示尚无主题，只写文案
    static QString pageStartScript(const QString &themeJson, bool dark, const QString &loadingText);

    // —— IMarkdownRenderer ——
    bool isReady() const override { return m_ready; }
    void setMarkdown(const QString &md) override;
    void setMode(int mode) override;
    void applyTheme(const QVariantMap &themeMap) override;   // 阶段 3 接 ThemeSerializer
    void setLayout(int maxContentWidth, bool center) override;
    void scrollToLine(double line) override;
    void highlightSearch(const QString &keyword, int currentIndex, bool caseSensitive) override;

signals:
    void ready();
    void scrollLineChanged(double line);   // 右栏用户滚动回传顶部可见源码行号（§4.6 双向）
    void contentChanged(const QString &md);  // 预留：编辑模式回写源码（本期不触发）

private slots:
    void onBridgeReady();
    // 按当前缓存的主题与文案重建页面起始脚本（内容未变则不动），对下一次页面加载生效
    void updatePageStartScript();

private:
    // 向页面下发内容并计数（ready 时据此判断上层是否已送来首份内容）
    void pushMarkdown(const QString &md);

    MarkdownBridge *m_bridge;
    QWebChannel *m_channel{nullptr};
    bool m_ready{false};
    // 最近一次主题（§4.7）：页面异步加载/崩溃 Reload 后 ready 时补发，否则主题丢失停留在浅色
    QString m_lastThemeJson;
    bool m_lastThemeDark = false;
    bool m_hasTheme = false;
    QColor m_lastThemeBg;                // 主题底色（无效色表示主题未给出）；init 时沿用，避免被默认白色覆盖
    // —— ready 前协议缓存（§5.3 时序）：页面异步加载完成前 JS 未接线，直接 emit 的信号全部丢失 ——
    QString m_pendingMd;                 // 待渲染内容（与上层 RenderThrottle 缓存叠加，双保险）
    bool m_hasPendingMd = false;
    quint64 m_contentSerial = 0;         // 已发出的 setMarkdownRequested 次数
    int m_lastLayoutMaxW = 0;            // 最近一次布局约束
    bool m_lastLayoutCenter = false;
    bool m_hasLayout = false;
    double m_lastScrollLine = 0.0;      // 最近一次同步行号（初始对齐：恢复光标后左栏非顶部）
    bool m_hasScroll = false;           // 与内容/布局/主题同型的有效标记（0.0＝回顶部亦有效）
    // 最近一次搜索高亮请求（ready 前缓存；内容重渲染后由 JS 侧自行重放，C++ 不重复推送）
    QString m_lastSearchKeyword;
    int m_lastSearchIndex = -1;
    bool m_lastSearchCaseSensitive = false;
    bool m_hasSearch = false;
};

#endif // MARKDOWNVIEW_H
