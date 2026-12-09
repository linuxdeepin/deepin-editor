// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ddlog.h"
#include "markdownview.h"
#include "themeserializer.h"
#include <QTimer>
#include <QFile>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QDesktopServices>
#include <QDir>
#include <QVariant>

namespace {
// 渲染页从 mdpage:// 自定义 scheme 加载（WebKit 不认识 Qt 的 qrc:）。
// 将 qrc 中的 editor/markdown/web 目录映射到 mdpage:///editor/markdown/web/。
const char kPageScheme[] = "mdpage";
const char kImageScheme[] = "mdimg";
const char kPageRoot[] = "/editor/markdown/web";

bool handlePageRequest(const QUrl &url, QByteArray *mimeType, QByteArray *data, QString *error)
{
    const QString path = QDir::cleanPath(url.path());
    if (path != QLatin1String(kPageRoot)
            && !path.startsWith(QString::fromLatin1(kPageRoot) + QLatin1Char('/'))) {
        if (error) *error = QStringLiteral("mdpage: path outside web root: %1").arg(path);
        return false;
    }
    QFile file(QLatin1Char(':') + path);
    if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("mdpage: resource not found: %1").arg(path);
        return false;
    }
    *data = file.readAll();
    *mimeType = QMimeDatabase().mimeTypeForFileNameAndData(path, *data).name().toUtf8();
    return true;
}

// mdimg:///abs/path → 读本地文件回给渲染进程（图片等静态资源）
bool handleImageRequest(const QUrl &url, QByteArray *mimeType, QByteArray *data, QString *error)
{
    // URL 解析可能把绝对路径首段规范化为 host（mdimg:///home/x → mdimg://home/x）
    QString path = url.path(QUrl::FullyDecoded);
    if (!url.host().isEmpty())
        path = QLatin1Char('/') + url.host() + path;
    QFileInfo fi(path);
    if (!fi.exists() || !fi.isFile()) {
        qCWarning(appLog) << "mdimg: resource not found:" << path;
        if (error) *error = QStringLiteral("mdimg: resource not found");
        return false;
    }
    // 路径遍历防护：canonical 规范化 + MIME 白名单（仅图片）
    const QString canonical = fi.canonicalFilePath();
    const QString mime = QMimeDatabase().mimeTypeForFile(fi).name();
    if (canonical.isEmpty() || !mime.startsWith(QLatin1String("image/"))) {
        qCWarning(appLog) << "mdimg: request denied (traversal or non-image):" << path << "mime:" << mime;
        if (error) *error = QStringLiteral("mdimg: request denied");
        return false;
    }
    QFile file(canonical);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("mdimg: open failed");
        return false;
    }
    *data = file.readAll();
    *mimeType = mime.toUtf8();
    qCDebug(appLog) << "mdimg: reply" << canonical << mime << data->size() << "bytes";
    return true;
}
} // namespace

MarkdownView::MarkdownView(QWidget *parent)
    : WpeWebView(parent)
    , m_bridge(new MarkdownBridge(this))
{
    connect(m_bridge, &MarkdownBridge::ready, this, &MarkdownView::onBridgeReady);
    connect(m_bridge, &MarkdownBridge::contentChanged, this, &MarkdownView::contentChanged);
    connect(m_bridge, &MarkdownBridge::scrollLineChanged, this, &MarkdownView::scrollLineChanged);
    // 外部链接转交系统浏览器打开，不在预览内导航（JS 点击拦截的主路径）。
    // scheme 白名单（安全审查 2026-08-19）：仅放行 http/https——JS 传入的 url 来自
    // md 内容，若直接交 QDesktopServices 会触发系统注册的任意协议处理程序
    // （如 file://、自定义协议），构成命令执行/敏感操作风险
    connect(m_bridge, &MarkdownBridge::openLinkRequested, this, [](const QString &urlStr) {
        const QUrl url(urlStr);
        const QString scheme = url.scheme().toLower();
        if (scheme == QLatin1String("http") || scheme == QLatin1String("https")) {
            qCInfo(appLog) << "MarkdownView: open external link in system browser:" << urlStr;
            QDesktopServices::openUrl(url);
        } else {
            qCWarning(appLog) << "MarkdownView: blocked link with non-whitelisted scheme:" << urlStr;
        }
    });
    // 说明：WebEngine 的 renderProcessTerminated 崩溃恢复在 WPE 下暂无对应实现；
    // WebKitWebView 的 web-process-terminated 信号可通过引擎层接入（后续增强）。
}

MarkdownView::~MarkdownView() = default;

void MarkdownView::init()
{
    m_channel = new QWebChannel(this);
    m_channel->registerObject(QStringLiteral("bridge"), m_bridge);
    page()->setWebChannel(m_channel);
    // 渲染页与本地图片都通过自定义 scheme 供给：
    //   mdpage:///editor/markdown/web/...  → qrc 中的前端产物（WebKit 不认识 qrc:）
    //   mdimg:///abs/path                 → md 引用的本地图片（WebKit 页面访问 file:// 受限）
    registerUriScheme(QString::fromLatin1(kPageScheme), handlePageRequest);
    registerUriScheme(QString::fromLatin1(kImageScheme), handleImageRequest);
    // 兜底（JS 点击拦截失效时）：页面若已导航到外部地址，转系统浏览器并 reload 回渲染页。
    // reload 后 onReady 重新触发，缓存四项（内容/布局/主题/滚动）按 §5.3 自动重放。
    connect(this, &WpeWebView::urlChanged, this, [this](const QUrl &url) {
        const QString scheme = url.scheme();
        if (scheme == QLatin1String("http") || scheme == QLatin1String("https")) {
            qCWarning(appLog) << "MarkdownView: external navigation blocked, delegating to browser:" << url;
            QDesktopServices::openUrl(url);
            reload();
        }
    });
    // 设置渲染层背景色，防止 JS bridge 注入深色 CSS 变量前白色闪烁
    page()->setBackgroundColor(Qt::white);
    load(QUrl(QStringLiteral("mdpage:///editor/markdown/web/milkdown.html")));
}

void MarkdownView::onBridgeReady()
{
    m_ready = true;
    // 页面（重新）就绪时补发缓存状态：JS 未接线期间到达的请求全部丢失（§5.3 时序）。
    // 顺序：内容 → 布局 → 主题 → 滚动（内容先渲染出高度，滚动比例才有意义；
    // JS 侧 renderMarkdown 完成后还会重放 lastRequestedLine 二次对齐）
    if (m_hasPendingMd) {
        m_hasPendingMd = false;
        emit m_bridge->setMarkdownRequested(m_pendingMd);
    }
    if (m_hasLayout)
        emit m_bridge->setLayoutRequested(m_lastLayoutMaxW, m_lastLayoutCenter);
    if (m_hasTheme)
        emit m_bridge->applyThemeRequested(m_lastThemeJson, m_lastThemeDark);
    // 行号为 0.0（回顶部）同样是有效状态，须与其他三项一样以独立标记判定，
    // 不可用 > 0 判断（否则回顶部语义被静默吞掉，安全/代码审查 2026-08-19）
    if (m_hasScroll)
        emit m_bridge->scrollToLineRequested(m_lastScrollLine);
    if (m_hasSearch)
        emit m_bridge->searchHighlightRequested(m_lastSearchKeyword, m_lastSearchIndex, m_lastSearchCaseSensitive);
    emit ready();
}

void MarkdownView::setMarkdown(const QString &md)
{
    // ready 前缓存，onBridgeReady 补发（上层 RenderThrottle 亦有缓存，此处为协议层双保险）
    m_pendingMd = md;
    m_hasPendingMd = true;
    emit m_bridge->setMarkdownRequested(md);
}

void MarkdownView::setMode(int mode)
{
    emit m_bridge->setModeRequested(mode == Editable);
}

void MarkdownView::applyTheme(const QVariantMap &themeMap)
{
    // §4.7：经 ThemeSerializer 序列化 themeMap 为 CSS 变量 JSON + 深浅色，emit 给 bridge。
    // 同时缓存：ready 前发出的信号 JS 侧尚未接线，onBridgeReady 时补发（§5.3 时序）
    const QString json = ThemeSerializer::serialize(themeMap);
    const bool dark = ThemeSerializer::isDark(themeMap);
    // 同步 Chromium 渲染层背景色，深色主题下即时绘制深色底色
    // （无需等 JS bridge 异步注入 CSS 变量，消除切换瞬间白色闪烁）
    QColor bgColor = QColor(themeMap.value(QStringLiteral("editor-colors"))
                            .toMap().value(QStringLiteral("background-color")).toString());
    if (bgColor.isValid())
        page()->setBackgroundColor(bgColor);
    m_lastThemeJson = json;
    m_lastThemeDark = dark;
    m_hasTheme = true;
    emit m_bridge->applyThemeRequested(json, dark);
}

void MarkdownView::setLayout(int maxContentWidth, bool center)
{
    m_lastLayoutMaxW = maxContentWidth;
    m_lastLayoutCenter = center;
    m_hasLayout = true;
    emit m_bridge->setLayoutRequested(maxContentWidth, center);
}

void MarkdownView::scrollToLine(double line)
{
    // 缓存：ready 前到达的初始对齐行号不丢失（恢复光标后左栏非 0 时初始同步）；
    // 以标记而非值判断有效性，0.0（回顶部）同样是可重放状态
    m_lastScrollLine = line;
    m_hasScroll = true;
    emit m_bridge->scrollToLineRequested(line);
}

void MarkdownView::highlightSearch(const QString &keyword, int currentIndex, bool caseSensitive)
{
    // 缓存同上：ready 前请求不丢失；空 keyword（清除）亦为有效状态，用标记而非值判断
    m_lastSearchKeyword = keyword;
    m_lastSearchIndex = currentIndex;
    m_lastSearchCaseSensitive = caseSensitive;
    m_hasSearch = true;
    emit m_bridge->searchHighlightRequested(keyword, currentIndex, caseSensitive);
}
