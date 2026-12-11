// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>
#include "stubext.h"
#include "markdownview.h"
#include "themeserializer.h"

#include <QApplication>
#include <QDesktopServices>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QMetaEnum>
#include <QMetaType>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineScript>
#include <QWebEngineScriptCollection>
#include <QWebEngineSettings>

// 分支清单（来源：markdownview.cpp）
// ctor: 连接 bridge 四信号 + renderProcessTerminated（无分支）
// init():
//   I1: profile 无 mdimgHandlerInstalled 属性 → installUrlSchemeHandler + setProperty
//   I2: 属性已为 true（同 profile 第二个视图）→ 跳过安装
//   I3: load(qrc:/editor/markdown/web/milkdown.html)
//   I4: page urlChanged → http/https → openUrl + load(qrc)；其他 scheme → 仅告警
//   I5: 页面起始脚本（DocumentCreation，缓存主题 + 加载文案）先于 load 安装
// onBridgeReady():
//   R1: m_hasPendingMd → 补发内容并清标记
//   R2: m_hasLayout → 补发布局
//   R3: m_hasTheme → 补发主题
//   R4: m_hasScroll（含 0.0 有效）→ 补发滚动
//   R5: emit ready()
//   R6: ready 后本轮无任何内容下发（上层节流未 flush，即空文档）→ 补发空内容
// setMarkdown/setLayout/scrollToLine: 缓存 + 即时 emit（无分支，参数与标记）
// applyTheme: 缓存 + 即时 emit + 记录底色 + 更新页面起始脚本
// updatePageStartScript: 不存在 → insert；已存在且内容未变 → 不动；内容变 → remove + insert
// setMode: mode==Editable → true，否则 false（含越界值）
// openLinkRequested lambda: scheme http/https → QDesktopServices::openUrl；否则拦截
// renderProcessTerminated lambda: m_ready=false + 300ms 后 Reload
//
// 用例映射：
// - Constructor_BareCreation_BridgeChildNotReady                       → ctor
// - BridgeSignals_ForwardedToViewSignals_PayloadIntact                  → ctor 连接
// - SetMarkdown_BeforeReady_EmitsAndCachesForReplay                    → setMarkdown/R1
// - SetMode_ReadOnlyEditableAndInvalid_EmitsMappedFlag                  → setMode 分支
// - ApplyTheme_DarkAndLightMaps_EmitsSerializedJsonAndFlag（TEST_P 2）  → applyTheme
// - SetLayout_MaxWidthAndCenter_EmitsExactParams                        → setLayout/R2
// - ScrollToLine_BoundaryValues_EmitsExactLine（TEST_P 3）              → scrollToLine/R4
// - OnBridgeReady_FullCache_ReplaysAllAndEmitsReady                     → R1-R5
// - OnBridgeReady_ZeroLineValid_ReplaysZeroScroll                      → R4（0.0 边界）
// - OnBridgeReady_NoCache_EmitsReadyThenEmptyContent                   → R1-R4 反例 + R6
// - OnBridgeReady_ContentDeliveredInsideReady_NoEmptyFollowUp          → R6 反例（ready 信号内上层已送内容）
// - OpenLink_HttpAndHttpsSchemes_DelegatedToDesktopServices             → 白名单
// - OpenLink_NonHttpScheme_BlockedWithoutDelegation                      → 拦截
// - RenderProcessTerminated_AliveView_MarksUnreadyAndReloads            → 恢复 lambda
// - Init_FreshProfile_InstallsHandlerRegistersChannelLoadsQrc           → I1/I3
// - Init_SecondViewSameProfile_SkipsHandlerReinstall                     → I2
// - UrlChanged_ExternalHttp_DelegatesToBrowserAndReloadsRenderPage       → I4 白名单
// - UrlChanged_NonHttpScheme_StaysInRenderPage                            → I4 反例
// - PageStartScript_NoTheme_StateCarriesLoadingTextOnly                   → pageStartScript 纯函数（无主题）
// - PageStartScript_FollowsTheme_StateCarriesSerializedThemeAndFlag       → pageStartScript 纯函数（TEST_P 深浅 3 组）
// - PageStartScript_SpecialCharactersInText_SurviveAsJsonLiteral          → 文案 JSON 字面量转义往返
// - PageStartScript_InstalledBeforeLoad_AndRebuiltOnThemeChange           → I5 / applyTheme / updatePageStartScript 三分支
// - PageStartScript_ThemeBeforeInit_ScriptAlreadyThemedAtLoad             → 生产调用序（先 applyTheme 后 init，不重复安装）
// - PageStartScript_Retranslate_TextUnchanged_NoScriptChurn                → retranslated → updatePageStartScript 连接
// - PageStartScript_RealCollection_InstalledOnceAndFollowsTheme           → 真实 QWebEngineScriptCollection 用法
//
// 最小清单自检：1 公开方法全覆盖（ctor/dtor/init/bridge/isReady/setMarkdown/setMode/
// applyTheme/setLayout/scrollToLine/scrollLine；onBridgeReady private 经 bridge 公开槽触发）
// ✔ 2 等价类 ✔ 3 边界（ratio 0/1、mode 越界、空缓存）✔ 4 TEST_P ×2（≥3 组）✔
// 5 分支映射 ✔ 6 I1-I4/R1-R5/模式分支全覆盖 ✔ 7 无异常路径 8 越界/拦截负面 ✔
// 9 fail/拦截后状态一致 ✔ 10 QDesktopServices/openUrl、QWebChannel::registerObject、
// QWebEngineView::load、QWebEnginePage::contentsSize/scrollPosition、profile 安装等
// 外部依赖一律 stub_ext（虚函数 triggerAction 用 VADDR）；QSignalSpy 验信号；不与 gMock 混用

class MarkdownViewTest : public ::testing::Test {
protected:
    static void SetUpTestSuite()
    {
        // QWidget 派生类必须 QApplication；offscreen 平台不产生真实窗口
        if (!QApplication::instance()) {
            static int argc = 1;
            static char argv0[] = "test_markdownview";
            static char *argv[] = { argv0, nullptr };
            s_app = new QApplication(argc, argv);
        }
        // renderProcessTerminated 信号参数类型（直接调用需注册）
        qRegisterMetaType<QWebEnginePage::RenderProcessTerminationStatus>(
            "QWebEnginePage::RenderProcessTerminationStatus");
    }

    static void TearDownTestSuite()
    {
        // 各用例 TearDown 已删除视图。
        // QApplication 故意不销毁：QtWebEngine 全局状态随首个 QCoreApplication
        // 初始化且不支持"删应用后重建"，本套件结束即删应用会使后续参数化套件
        // （ViewThemeParamTest/ViewLineParamTest 重建 QApplication 后）中的真实
        // 页面调用（applyTheme → QWebEnginePage::setBackgroundColor）访问悬挂
        // 状态而段错误；应用保留至进程退出（与 tests/editor_wrapper 策略一致）
        if (s_app)
            s_app->processEvents(QEventLoop::AllEvents, 100);
    }

    void SetUp() override
    {
        stub.clear();
        openUrlCount = 0;
        loadCount = 0;
        registerCount = 0;
        installCount = 0;
        reloadCount = 0;
        lastOpenedUrl.clear();
        lastLoadedUrl.clear();
        fakeScripts.clear();
        scriptInsertCalls = 0;
        scriptRemoveCalls = 0;
        scriptInsertCallsAtLoad = -1;
        mdCountAtReady = -1;
        mdEmits = 0;

        // QDesktopServices::openUrl 静态：禁止真实调起系统浏览器
        stub.set_lamda(&QDesktopServices::openUrl,
                       [this](const QUrl &url) -> bool {
                           ++openUrlCount;
                           lastOpenedUrl = url;
                           return true;
                       });
        // load 重载：精确 static_cast 到 QUrl 版本
        stub.set_lamda(static_cast<void (QWebEngineView::*)(const QUrl &)>(&QWebEngineView::load),
                       [this](QWebEngineView *, const QUrl &url) {
                           ++loadCount;
                           lastLoadedUrl = url;
                       });
        // WebChannel 注册（避免真实 JS 侧握手状态）
        stub.set_lamda(&QWebChannel::registerObject,
                       [this](QWebChannel *, const QString &id, QObject *) {
                           ++registerCount;
                           lastRegisteredId = id;
                       });
        // mdimg handler 安装（真实安装无必要，计数区分 I1/I2）
        stub.set_lamda(&QWebEngineProfile::installUrlSchemeHandler,
                       [this](QWebEngineProfile *, const QByteArray &, QWebEngineUrlSchemeHandler *) {
                           ++installCount;
                       });
        // 崩溃恢复 Reload（虚函数 → VADDR）
        stub.set_lamda(VADDR(QWebEnginePage, triggerAction),
                       [this](QWebEnginePage *, QWebEnginePage::WebAction action, bool) {
                           if (action == QWebEnginePage::Reload)
                               ++reloadCount;
                       });

        obj = new MarkdownView();
    }

    void TearDown() override
    {
        delete obj;   // 触发析构函数覆盖；QWebEngineView/页面递归删除
        obj = nullptr;
        stub.clear();
    }

    // 页面脚本集合换成本地内存模型（PageStartScript_* 用例）：真实集合无增删信号，
    // "是否重建、何时安装"只能经 insert/remove 调用次数与 load 时刻快照观测
    void fakePageScripts()
    {
        stub.set_lamda(
                static_cast<void (QWebEngineScriptCollection::*)(const QWebEngineScript &)>(&QWebEngineScriptCollection::insert),
                [this](QWebEngineScriptCollection *, const QWebEngineScript &script) {
                    fakeScripts.append(script);
                    ++scriptInsertCalls;
                });
        stub.set_lamda(&QWebEngineScriptCollection::remove,
                       [this](QWebEngineScriptCollection *, const QWebEngineScript &script) -> bool {
                           ++scriptRemoveCalls;
                           return fakeScripts.removeOne(script);
                       });
        stub.set_lamda(&QWebEngineScriptCollection::toList,
                       [this](QWebEngineScriptCollection *) -> QList<QWebEngineScript> {
                           return fakeScripts;
                       });
    }

    // load 时记录已安装脚本次数（覆盖 SetUp 的 load stub），断言起始脚本先于 load 安装
    void recordScriptInsertsAtLoad()
    {
        stub.set_lamda(static_cast<void (QWebEngineView::*)(const QUrl &)>(&QWebEngineView::load),
                       [this](QWebEngineView *, const QUrl &) {
                           ++loadCount;
                           scriptInsertCallsAtLoad = scriptInsertCalls;
                       });
    }

    static QApplication *s_app;
    stub_ext::StubExt stub;
    MarkdownView *obj = nullptr;
    int openUrlCount = 0;
    int loadCount = 0;
    int registerCount = 0;
    int installCount = 0;
    int reloadCount = 0;
    QUrl lastOpenedUrl;
    QUrl lastLoadedUrl;
    QString lastRegisteredId;
    QList<QWebEngineScript> fakeScripts;
    int scriptInsertCalls = 0;
    int scriptRemoveCalls = 0;
    int scriptInsertCallsAtLoad = -1;
    int mdCountAtReady = -1;            // ready 信号发出时已下发的内容次数（断言 ready 先于补发）
    int mdEmits = 0;                    // setMarkdownRequested 发出次数（计数放夹具成员，避免 lambda 捕获局部引用）
};

QApplication *MarkdownViewTest::s_app = nullptr;

TEST_F(MarkdownViewTest, Constructor_BareCreation_BridgeChildNotReady)
{
    // Arrange & Act（SetUp 已构造，未 init）

    // Assert：bridge 为子对象且未就绪（构造分离契约：不启动 WebEngine 渲染）
    EXPECT_NE(obj->bridge(), nullptr);
    EXPECT_EQ(obj->bridge()->parent(), obj);
    EXPECT_FALSE(obj->isReady());   // 期望 false 边：ready 仅在 onBridgeReady 后
}

TEST_F(MarkdownViewTest, ModeEnum_MetaObjectRegistration_KeysAndValuesMapped)
{
    // Arrange：Q_ENUM(Mode) 生成的元信息（QMetaEnum/QMetaType 注册路径）

    // Act
    const QMetaEnum me = QMetaEnum::fromType<MarkdownView::Mode>();
    const QMetaType mt = QMetaType::fromType<MarkdownView::Mode>();

    // Assert：枚举↔字符串双向映射与所属元对象
    EXPECT_EQ(me.keyCount(), 2);
    EXPECT_STREQ(me.valueToKey(MarkdownView::ReadOnly), "ReadOnly");
    EXPECT_STREQ(me.valueToKey(MarkdownView::Editable), "Editable");
    EXPECT_EQ(me.keyToValue("Editable"), int(MarkdownView::Editable));
    EXPECT_EQ(mt.metaObject(), &MarkdownView::staticMetaObject);

    // QVariant 打包/解包枚举（QMetaType 名称注册路径）
    const QVariant packed = QVariant::fromValue(MarkdownView::Editable);
    EXPECT_EQ(packed.userType(), mt.id());
    EXPECT_EQ(packed.value<MarkdownView::Mode>(), MarkdownView::Editable);
    EXPECT_EQ(mt.name(), QByteArray("MarkdownView::Mode"));

    // Q_ENUM 生成的 friend 辅助函数（ADL 可达；constexpr 常规路径编译期折叠，
    // 显式调用保证运行时执行覆盖）
    EXPECT_STREQ(qt_getEnumName(MarkdownView::ReadOnly), "Mode");
    EXPECT_EQ(qt_getEnumMetaObject(MarkdownView::Editable), &MarkdownView::staticMetaObject);
}

TEST_F(MarkdownViewTest, BridgeSignals_ForwardedToViewSignals_PayloadIntact)
{
    // Arrange：ctor 中 bridge→view 的 contentChanged/scrollLineChanged 转发
    QSignalSpy contentSpy(obj, &MarkdownView::contentChanged);
    QSignalSpy scrollSpy(obj, &MarkdownView::scrollLineChanged);

    // Act：经 bridge 公开槽注入（JS 侧来源等价路径）
    obj->bridge()->onContentChanged(QStringLiteral("# live"));
    obj->bridge()->onScrollLine(120.0);

    // Assert
    ASSERT_EQ(contentSpy.count(), 1);
    EXPECT_EQ(contentSpy.at(0).at(0).toString(), QString("# live"));
    ASSERT_EQ(scrollSpy.count(), 1);
    EXPECT_DOUBLE_EQ(scrollSpy.at(0).at(0).toDouble(), 120.0);
}

TEST_F(MarkdownViewTest, SetMarkdown_BeforeReady_EmitsAndCachesForReplay)
{
    // Arrange
    QSignalSpy mdSpy(obj->bridge(), &MarkdownBridge::setMarkdownRequested);

    // Act：ready 前推送（JS 未接线，协议层双保险缓存）
    obj->setMarkdown(QStringLiteral("# cached"));

    // Assert：即时 emit 一次 + 未就绪（缓存待补发）
    EXPECT_EQ(mdSpy.count(), 1);
    EXPECT_EQ(mdSpy.at(0).at(0).toString(), QString("# cached"));
    EXPECT_FALSE(obj->isReady());

    // Act 2：内核就绪 → 补发缓存内容
    QSignalSpy readySpy(obj, &MarkdownView::ready);
    obj->bridge()->onReady();

    // Assert 2：累计两次（即时+补发）且 ready
    EXPECT_EQ(mdSpy.count(), 2);
    EXPECT_EQ(mdSpy.at(1).at(0).toString(), QString("# cached"));
    EXPECT_EQ(readySpy.count(), 1);
    EXPECT_TRUE(obj->isReady());   // 期望 true 边：onBridgeReady 置位
}

TEST_F(MarkdownViewTest, HighlightSearch_BeforeReady_EmitsAndCachesForReplay)
{
    // Arrange：与 setMarkdown 同型的协议缓存契约（含清除态的有效性）
    QSignalSpy searchSpy(obj->bridge(), &MarkdownBridge::searchHighlightRequested);

    // Act：ready 前推送（当前命中序号 2、大小写敏感）
    obj->highlightSearch(QStringLiteral("foo"), 2, true);

    // Assert：即时 emit + 参数精确 + 未就绪（缓存待补发）
    EXPECT_EQ(searchSpy.count(), 1);
    EXPECT_EQ(searchSpy.at(0).at(0).toString(), QString("foo"));
    EXPECT_EQ(searchSpy.at(0).at(1).toInt(), 2);
    EXPECT_TRUE(searchSpy.at(0).at(2).toBool());
    EXPECT_FALSE(obj->isReady());

    // Act 2：内核就绪 → 补发；随后清除态同样即时 emit（空关键词为有效状态）
    QSignalSpy readySpy(obj, &MarkdownView::ready);
    obj->bridge()->onReady();
    obj->highlightSearch(QString(), -1, false);

    // Assert 2：补发一次 + 清除一次，参数逐项精确
    EXPECT_EQ(searchSpy.count(), 3);
    EXPECT_EQ(searchSpy.at(1).at(0).toString(), QString("foo"));
    EXPECT_EQ(searchSpy.at(1).at(1).toInt(), 2);
    EXPECT_TRUE(searchSpy.at(1).at(2).toBool());
    EXPECT_TRUE(searchSpy.at(2).at(0).toString().isEmpty());
    EXPECT_EQ(searchSpy.at(2).at(1).toInt(), -1);
    EXPECT_FALSE(searchSpy.at(2).at(2).toBool());
    EXPECT_EQ(readySpy.count(), 1);
    EXPECT_TRUE(obj->isReady());
}

TEST_F(MarkdownViewTest, SetMode_ReadOnlyEditableAndInvalid_EmitsMappedFlag)
{
    // Arrange
    QSignalSpy modeSpy(obj->bridge(), &MarkdownBridge::setModeRequested);

    // Act：ReadOnly(0) / Editable(1) / 越界值(99)
    obj->setMode(MarkdownView::ReadOnly);
    obj->setMode(MarkdownView::Editable);
    obj->setMode(99);

    // Assert：映射为 editable 布尔，仅 Editable(1) 为 true
    ASSERT_EQ(modeSpy.count(), 3);
    EXPECT_FALSE(modeSpy.at(0).at(0).toBool());
    EXPECT_TRUE(modeSpy.at(1).at(0).toBool());
    EXPECT_FALSE(modeSpy.at(2).at(0).toBool());   // 越界按非 Editable 处理
}

// —— applyTheme 深浅两态（同断言逻辑成组）——
namespace {
struct ThemeCase {
    QString bg;
    QString fg;
    bool expectedDark;
};
const ThemeCase kThemeCases[] = {
    { "#1e1e1e", "#eeeeee", true },
    { "#ffffff", "#1f1f1f", false },
    { "#252525", "#d0d0d0", true },
};
} // namespace

class ViewThemeParamTest : public MarkdownViewTest,
                           public ::testing::WithParamInterface<ThemeCase> {
};

TEST_P(ViewThemeParamTest, ApplyTheme_DarkAndLightMaps_EmitsSerializedJsonAndFlag)
{
    // Arrange
    const auto &c = GetParam();
    QVariantMap theme;
    QVariantMap ec;
    ec["background-color"] = c.bg;
    ec["text-color"] = c.fg;
    theme["editor-colors"] = ec;
    const QString expectedJson = ThemeSerializer::serialize(theme);
    QSignalSpy themeSpy(obj->bridge(), &MarkdownBridge::applyThemeRequested);

    // Act
    obj->applyTheme(theme);

    // Assert：序列化 JSON 与深浅标志精确（阶段 3 ThemeSerializer 集成契约）
    EXPECT_EQ(themeSpy.count(), 1);
    EXPECT_EQ(themeSpy.at(0).at(0).toString(), expectedJson);
    EXPECT_EQ(themeSpy.at(0).at(1).toBool(), c.expectedDark);
    EXPECT_EQ(ThemeSerializer::isDark(theme), c.expectedDark);
}

INSTANTIATE_TEST_SUITE_P(ViewThemes, ViewThemeParamTest,
                         ::testing::ValuesIn(kThemeCases));

// —— 页面起始脚本：加载指示器早于 bridge 就绪显示，其底色/深浅色/文案须在页面脚本执行前注入 ——
namespace {
// 取页面中唯一的 DocumentCreation 脚本（无则返回默认构造的空脚本）
QWebEngineScript documentStartScript(QWebEnginePage *page)
{
    const QList<QWebEngineScript> list = page->scripts().toList();
    for (const QWebEngineScript &s : list) {
        if (s.injectionPoint() == QWebEngineScript::DocumentCreation)
            return s;
    }
    return QWebEngineScript();
}

// 脚本是否为空（QWebEngineScript 无 isNull：以脚本名为空判定）
bool isNullScript(const QWebEngineScript &script)
{
    return script.name().isEmpty();
}

// 截出脚本源码 "var s=<JSON>;" 中的状态对象
QJsonObject pageStartState(const QString &source)
{
    const qsizetype begin = source.indexOf(QLatin1String("var s=")) + 6;
    const qsizetype end = source.indexOf(QLatin1String(";function apply()"), begin);
    return QJsonDocument::fromJson(source.mid(begin, end - begin).toUtf8()).object();
}

QVariantMap makeTheme(const QString &bg, const QString &fg)
{
    QVariantMap ec;
    ec["background-color"] = bg;
    ec["text-color"] = fg;
    QVariantMap theme;
    theme["editor-colors"] = ec;
    return theme;
}
} // namespace

TEST_F(MarkdownViewTest, PageStartScript_NoTheme_StateCarriesLoadingTextOnly)
{
    // Act：尚无主题（先 init 后 applyTheme 的调用序）
    const QString source = MarkdownView::pageStartScript(QString(), false, QStringLiteral("Loading..."));

    // Assert：状态仅深浅标志 + 文案，不带 theme（页面沿用默认浅色底，不误置 data-theme）
    const QJsonObject state = pageStartState(source);
    EXPECT_EQ(state.keys(), (QStringList { "dark", "loadingText" }));
    EXPECT_FALSE(state.value("dark").toBool());
    EXPECT_EQ(state.value("loadingText").toString(), QString("Loading..."));
    // 文案写入 CSS 变量供 .md-loading-text::before 使用
    EXPECT_TRUE(source.contains(QLatin1String("r.style.setProperty('--md-loading-text',JSON.stringify(s.loadingText))")));
    // DocumentCreation 注入时 <html> 尚未创建：须先判断、不存在则观察其挂入，不可直接取 documentElement
    EXPECT_TRUE(source.contains(QLatin1String("if(document.documentElement){apply();return;}")));
    EXPECT_TRUE(source.contains(QLatin1String("o.observe(document,{childList:true})")));
}

TEST_P(ViewThemeParamTest, PageStartScript_FollowsTheme_StateCarriesSerializedThemeAndFlag)
{
    // Arrange：与 applyThemeRequested 同一份序列化结果
    const auto &c = GetParam();
    const QString themeJson = ThemeSerializer::serialize(makeTheme(c.bg, c.fg));

    // Act
    const QString source = MarkdownView::pageStartScript(themeJson, c.expectedDark, QStringLiteral("Loading..."));

    // Assert：主题变量原样携带 + 深浅标志一致（bridge 就绪后 applyThemeRequested 补发幂等）
    const QJsonObject state = pageStartState(source);
    EXPECT_EQ(state.value("theme").toObject(), QJsonDocument::fromJson(themeJson.toUtf8()).object());
    EXPECT_EQ(state.value("dark").toBool(), c.expectedDark);
    EXPECT_TRUE(source.contains(QLatin1String("r.setAttribute('data-theme',s.dark?'dark':'light')")));
}

TEST_F(MarkdownViewTest, PageStartScript_SpecialCharactersInText_SurviveAsJsonLiteral)
{
    // Arrange：引号/反斜杠/换行/HTML 结束标签/行分隔符/非 ASCII
    const QString text = QStringLiteral("a\"b\\c\nd</script>\u2028加载中…");

    // Act & Assert：状态对象为合法 JSON，文案无损往返
    const QJsonObject state = pageStartState(MarkdownView::pageStartScript(QString(), false, text));
    EXPECT_EQ(state.value("loadingText").toString(), text);
}

TEST_F(MarkdownViewTest, PageStartScript_InstalledBeforeLoad_AndRebuiltOnThemeChange)
{
    // Arrange：脚本集合内存模型 + load 时刻快照
    fakePageScripts();
    recordScriptInsertsAtLoad();

    // Act 1：init → insert 分支，且先于 load()
    obj->init();

    // Assert 1：DocumentCreation 注入点、仅主框架，状态仅文案
    ASSERT_EQ(scriptInsertCalls, 1);
    EXPECT_EQ(scriptRemoveCalls, 0);
    EXPECT_EQ(loadCount, 1);
    EXPECT_EQ(scriptInsertCallsAtLoad, 1);
    ASSERT_EQ(fakeScripts.size(), 1);
    EXPECT_EQ(fakeScripts.first().injectionPoint(), QWebEngineScript::DocumentCreation);
    EXPECT_FALSE(fakeScripts.first().runsOnSubFrames());
    EXPECT_EQ(pageStartState(fakeScripts.first().sourceCode()).keys(), (QStringList { "dark", "loadingText" }));

    // Act 2：应用深色主题 → 内容变 → remove + insert
    const QVariantMap darkTheme = makeTheme("#1e1e1e", "#eeeeee");
    obj->applyTheme(darkTheme);

    // Assert 2：仅一个起始脚本，内容带主题与深色标志
    ASSERT_EQ(scriptInsertCalls, 2);
    EXPECT_EQ(scriptRemoveCalls, 1);
    ASSERT_EQ(fakeScripts.size(), 1);
    const QJsonObject darkState = pageStartState(fakeScripts.first().sourceCode());
    EXPECT_EQ(darkState.value("theme").toObject(),
              QJsonDocument::fromJson(ThemeSerializer::serialize(darkTheme).toUtf8()).object());
    EXPECT_TRUE(darkState.value("dark").toBool());

    // Act 3：同一主题重复应用 → 内容未变 → 不动
    obj->applyTheme(darkTheme);

    // Assert 3
    EXPECT_EQ(scriptInsertCalls, 2);
    EXPECT_EQ(scriptRemoveCalls, 1);

    // Act 4：切浅色主题 → 再次重建为浅色
    obj->applyTheme(makeTheme("#ffffff", "#1f1f1f"));

    // Assert 4
    EXPECT_EQ(scriptInsertCalls, 3);
    EXPECT_EQ(scriptRemoveCalls, 2);
    EXPECT_EQ(fakeScripts.size(), 1);
    EXPECT_FALSE(pageStartState(fakeScripts.first().sourceCode()).value("dark").toBool());
}

TEST_F(MarkdownViewTest, PageStartScript_ThemeBeforeInit_ScriptAlreadyThemedAtLoad)
{
    // Arrange：生产调用序（EditWrapper 先 applyTheme 后 init）
    fakePageScripts();
    recordScriptInsertsAtLoad();
    obj->applyTheme(makeTheme("#252525", "#d0d0d0"));
    ASSERT_EQ(scriptInsertCalls, 1);   // applyTheme 即安装

    // Act
    obj->init();

    // Assert：load 之前脚本已就位且带主题；init 不重复安装
    EXPECT_EQ(scriptInsertCalls, 1);
    EXPECT_EQ(scriptRemoveCalls, 0);
    EXPECT_EQ(scriptInsertCallsAtLoad, 1);
    EXPECT_EQ(loadCount, 1);
    ASSERT_EQ(fakeScripts.size(), 1);
    EXPECT_TRUE(pageStartState(fakeScripts.first().sourceCode()).value("dark").toBool());
}

TEST_F(MarkdownViewTest, PageStartScript_Retranslate_TextUnchanged_NoScriptChurn)
{
    // Arrange
    fakePageScripts();
    obj->init();
    ASSERT_EQ(scriptInsertCalls, 1);

    // Act：语言切换 → retranslated → updatePageStartScript（C locale 下文案不变）
    obj->bridge()->retranslate();

    // Assert：内容未变不重建，脚本仍在
    EXPECT_EQ(scriptInsertCalls, 1);
    EXPECT_EQ(scriptRemoveCalls, 0);
    ASSERT_EQ(fakeScripts.size(), 1);
    EXPECT_EQ(pageStartState(fakeScripts.first().sourceCode()).value("loadingText").toString(),
              QString("Loading..."));
}

TEST_F(MarkdownViewTest, PageStartScript_RealCollection_InstalledOnceAndFollowsTheme)
{
    // Arrange：不替换脚本集合，验证对真实 QWebEngineScriptCollection 的用法
    //（toList 可见、remove + insert 后仍只一份）

    // Act 1
    obj->init();

    // Assert 1
    const QWebEngineScript installed = documentStartScript(obj->page());
    ASSERT_FALSE(isNullScript(installed));
    EXPECT_EQ(obj->page()->scripts().count(), 1);
    EXPECT_EQ(installed.injectionPoint(), QWebEngineScript::DocumentCreation);
    EXPECT_EQ(installed.worldId(), QWebEngineScript::MainWorld);
    EXPECT_EQ(pageStartState(installed.sourceCode()).keys(), (QStringList { "dark", "loadingText" }));

    // Act 2
    obj->applyTheme(makeTheme("#1e1e1e", "#eeeeee"));
    obj->applyTheme(makeTheme("#1e1e1e", "#eeeeee"));

    // Assert 2：主题进入脚本，且集合里仍只有一份
    const QWebEngineScript themed = documentStartScript(obj->page());
    ASSERT_FALSE(isNullScript(themed));
    EXPECT_EQ(obj->page()->scripts().count(), 1);
    EXPECT_NE(themed.sourceCode(), installed.sourceCode());
    EXPECT_TRUE(pageStartState(themed.sourceCode()).value("dark").toBool());
}

TEST_F(MarkdownViewTest, SetLayout_MaxWidthAndCenter_EmitsExactParams)
{
    // Arrange
    QSignalSpy layoutSpy(obj->bridge(), &MarkdownBridge::setLayoutRequested);

    // Act：居中约束与半幅无限宽两种布局
    obj->setLayout(800, true);
    obj->setLayout(0, false);

    // Assert
    ASSERT_EQ(layoutSpy.count(), 2);
    EXPECT_EQ(layoutSpy.at(0).at(0).toInt(), 800);
    EXPECT_TRUE(layoutSpy.at(0).at(1).toBool());
    EXPECT_EQ(layoutSpy.at(1).at(0).toInt(), 0);   // 0=不限最大宽边界
    EXPECT_FALSE(layoutSpy.at(1).at(1).toBool());
}

// —— scrollToLine 边界值成组（0=顶部 / 中段 / 末行）——
namespace {
struct ViewLineCase {
    double line;
};
const ViewLineCase kViewLineCases[] = {
    { 0.0 },
    { 120.5 },
    { 299.0 },
};
} // namespace

class ViewLineParamTest : public MarkdownViewTest,
                          public ::testing::WithParamInterface<ViewLineCase> {
};

TEST_P(ViewLineParamTest, ScrollToLine_BoundaryValues_EmitsExactLine)
{
    // Arrange
    const double line = GetParam().line;
    QSignalSpy scrollSpy(obj->bridge(), &MarkdownBridge::scrollToLineRequested);

    // Act
    obj->scrollToLine(line);

    // Assert
    EXPECT_EQ(scrollSpy.count(), 1);
    EXPECT_DOUBLE_EQ(scrollSpy.at(0).at(0).toDouble(), line);
}

INSTANTIATE_TEST_SUITE_P(ViewLineBoundaries, ViewLineParamTest,
                         ::testing::ValuesIn(kViewLineCases));

TEST_F(MarkdownViewTest, OnBridgeReady_FullCache_ReplaysAllAndEmitsReady)
{
    // Arrange：ready 前塞满五类缓存（内容/布局/主题/滚动/搜索高亮）
    QSignalSpy mdSpy(obj->bridge(), &MarkdownBridge::setMarkdownRequested);
    QSignalSpy layoutSpy(obj->bridge(), &MarkdownBridge::setLayoutRequested);
    QSignalSpy themeSpy(obj->bridge(), &MarkdownBridge::applyThemeRequested);
    QSignalSpy scrollSpy(obj->bridge(), &MarkdownBridge::scrollToLineRequested);
    QSignalSpy searchSpy(obj->bridge(), &MarkdownBridge::searchHighlightRequested);
    QSignalSpy readySpy(obj, &MarkdownView::ready);
    QVariantMap theme;
    QVariantMap ec;
    ec["background-color"] = "#1e1e1e";
    theme["editor-colors"] = ec;
    obj->setMarkdown(QStringLiteral("body"));
    obj->setLayout(800, true);
    obj->applyTheme(theme);
    obj->scrollToLine(42.0);
    obj->highlightSearch(QStringLiteral("body"), 0, false);
    EXPECT_EQ(mdSpy.count(), 1);   // 前置即时 emit

    // Act：内核就绪
    obj->bridge()->onReady();

    // Assert：五类全部补发（即时 1 次 + 补发 1 次 = 2）+ ready 恰一次
    EXPECT_EQ(mdSpy.count(), 2);
    EXPECT_EQ(mdSpy.at(1).at(0).toString(), QString("body"));
    EXPECT_EQ(layoutSpy.count(), 2);
    EXPECT_EQ(layoutSpy.at(1).at(0).toInt(), 800);
    EXPECT_TRUE(layoutSpy.at(1).at(1).toBool());
    EXPECT_EQ(themeSpy.count(), 2);
    EXPECT_EQ(themeSpy.at(1).at(1).toBool(), true);
    EXPECT_EQ(scrollSpy.count(), 2);
    EXPECT_DOUBLE_EQ(scrollSpy.at(1).at(0).toDouble(), 42.0);
    EXPECT_EQ(searchSpy.count(), 2);
    EXPECT_EQ(searchSpy.at(1).at(0).toString(), QString("body"));
    EXPECT_EQ(searchSpy.at(1).at(1).toInt(), 0);
    EXPECT_FALSE(searchSpy.at(1).at(2).toBool());
    EXPECT_EQ(readySpy.count(), 1);
    EXPECT_TRUE(obj->isReady());
}

TEST_F(MarkdownViewTest, OnBridgeReady_ZeroLineValid_ReplaysZeroScroll)
{
    // Arrange：0.0（回顶部）是有效状态，以独立标记而非值判断
    QSignalSpy scrollSpy(obj->bridge(), &MarkdownBridge::scrollToLineRequested);
    QSignalSpy readySpy(obj, &MarkdownView::ready);
    obj->scrollToLine(0.0);

    // Act
    obj->bridge()->onReady();

    // Assert：0.0 未被吞掉（即时 1 次 + 补发 1 次）
    EXPECT_EQ(scrollSpy.count(), 2);
    EXPECT_DOUBLE_EQ(scrollSpy.at(1).at(0).toDouble(), 0.0);
    EXPECT_EQ(readySpy.count(), 1);
}

TEST_F(MarkdownViewTest, OnBridgeReady_NoCache_EmitsReadyThenEmptyContent)
{
    // Arrange：从未 set 过任何状态
    QSignalSpy mdSpy(obj->bridge(), &MarkdownBridge::setMarkdownRequested);
    QSignalSpy layoutSpy(obj->bridge(), &MarkdownBridge::setLayoutRequested);
    QSignalSpy themeSpy(obj->bridge(), &MarkdownBridge::applyThemeRequested);
    QSignalSpy scrollSpy(obj->bridge(), &MarkdownBridge::scrollToLineRequested);
    QSignalSpy searchSpy(obj->bridge(), &MarkdownBridge::searchHighlightRequested);
    QSignalSpy readySpy(obj, &MarkdownView::ready);
    QObject::connect(obj->bridge(), &MarkdownBridge::setMarkdownRequested, obj, [this]() { ++mdEmits; });
    QObject::connect(obj, &MarkdownView::ready, obj, [this]() { mdCountAtReady = mdEmits; });

    // Act
    obj->bridge()->onReady();

    // Assert：布局/主题/滚动/搜索均不补发；ready 先于内容；随后补发恰一次空内容
    //（页面加载指示器以首份内容渲染为收尾时机，空文档须有确定的收尾信号）
    EXPECT_EQ(readySpy.count(), 1);
    EXPECT_EQ(mdCountAtReady, 0);
    EXPECT_EQ(layoutSpy.count(), 0);
    EXPECT_EQ(themeSpy.count(), 0);
    EXPECT_EQ(scrollSpy.count(), 0);
    EXPECT_EQ(searchSpy.count(), 0);
    ASSERT_EQ(mdSpy.count(), 1);
    EXPECT_EQ(mdSpy.at(0).at(0).toString(), QString());
    EXPECT_TRUE(obj->isReady());
}

TEST_F(MarkdownViewTest, OnBridgeReady_ContentDeliveredInsideReady_NoEmptyFollowUp)
{
    // Arrange：模拟宿主（EditWrapper）在 ready 信号内经 RenderThrottle 同步送来首份内容
    QSignalSpy mdSpy(obj->bridge(), &MarkdownBridge::setMarkdownRequested);
    QSignalSpy readySpy(obj, &MarkdownView::ready);
    QObject::connect(obj, &MarkdownView::ready, obj, [this]() { obj->setMarkdown(QStringLiteral("from host")); });

    // Act
    obj->bridge()->onReady();

    // Assert：仅宿主送来的那一次，其后不再补发空内容（否则指示器先于内容收起）
    ASSERT_EQ(mdSpy.count(), 1);
    EXPECT_EQ(mdSpy.at(0).at(0).toString(), QString("from host"));
    EXPECT_EQ(readySpy.count(), 1);
}

TEST_F(MarkdownViewTest, OpenLink_HttpAndHttpsSchemes_DelegatedToDesktopServices)
{
    // Arrange：JS 点击拦截主路径 → bridge openLinkRequested → 系统浏览器（已 stub）

    // Act
    obj->bridge()->onOpenLink(QStringLiteral("https://example.org/doc"));
    obj->bridge()->onOpenLink(QStringLiteral("http://example.org/other"));

    // Assert：白名单内两 scheme 均转交且 URL 原样
    EXPECT_EQ(openUrlCount, 2);
    EXPECT_EQ(lastOpenedUrl.toString(), QString("http://example.org/other"));
}

TEST_F(MarkdownViewTest, OpenLink_NonHttpScheme_BlockedWithoutDelegation)
{
    // Arrange：安全审查——任意协议处理程序风险，非白名单一律拦截
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString fileUrl = QUrl::fromLocalFile(dir.filePath("x.html")).toString();

    // Act
    obj->bridge()->onOpenLink(fileUrl);
    obj->bridge()->onOpenLink(QStringLiteral("javascript:alert(1)"));

    // Assert：无转交、无崩溃、就绪状态未受影响（强安全不变式）
    EXPECT_EQ(openUrlCount, 0);
    EXPECT_FALSE(obj->isReady());
}

TEST_F(MarkdownViewTest, RenderProcessTerminated_AliveView_MarksUnreadyAndReloads)
{
    // Arrange：先就绪，再模拟渲染进程终止
    obj->bridge()->onReady();
    ASSERT_TRUE(obj->isReady());

    // Act：发出 renderProcessTerminated（异步恢复经 300ms singleShot）
    QMetaObject::invokeMethod(obj, "renderProcessTerminated",
                              Q_ARG(QWebEnginePage::RenderProcessTerminationStatus,
                                    QWebEnginePage::NormalTerminationStatus),
                              Q_ARG(int, 0));
    EXPECT_FALSE(obj->isReady());   // 同步置位：期望 false 边

    // Arrange 2：等待 300ms 定时器触发（页面仍在，事件循环驱动）
    QElapsedTimer elapsed;
    elapsed.start();
    while (elapsed.elapsed() < 700 && reloadCount == 0)
        QApplication::processEvents(QEventLoop::AllEvents, 50);

    // Assert：恢复路径执行了页面 Reload
    EXPECT_EQ(reloadCount, 1);
    EXPECT_EQ(openUrlCount, 0);   // 恢复不触外部浏览器
}

TEST_F(MarkdownViewTest, Init_FreshProfile_InstallsHandlerRegistersChannelLoadsQrc)
{
    // Arrange：默认 profile 尚未安装标记（进程内首视图；若先前用例已装则走 I2 用例断言）
    QWebEngineProfile *profile = obj->page()->profile();
    profile->setProperty("mdimgHandlerInstalled", QVariant());   // 重置为无效，确保 I1 路径

    // Act
    obj->init();

    // Assert：I1 安装 + 属性置位 + 通道注册 + 加载渲染页
    EXPECT_EQ(installCount, 1);
    EXPECT_EQ(profile->property("mdimgHandlerInstalled").toBool(), true);
    EXPECT_EQ(registerCount, 1);
    EXPECT_EQ(lastRegisteredId, QString("bridge"));
    EXPECT_EQ(loadCount, 1);
    EXPECT_EQ(lastLoadedUrl.toString(), QString("qrc:/editor/markdown/web/milkdown.html"));
}

TEST_F(MarkdownViewTest, Init_SecondViewSameProfile_SkipsHandlerReinstall)
{
    // Arrange：首个视图已完成安装（属性置位）
    QWebEngineProfile *profile = obj->page()->profile();
    profile->setProperty("mdimgHandlerInstalled", true);
    MarkdownView second;

    // Act
    second.init();

    // Assert：I2 分支——不再安装，但通道注册与页面加载照常
    EXPECT_EQ(installCount, 0);
    EXPECT_EQ(registerCount, 1);
    EXPECT_EQ(loadCount, 1);
    EXPECT_EQ(profile->property("mdimgHandlerInstalled").toBool(), true);
}

TEST_F(MarkdownViewTest, UrlChanged_ExternalHttp_DelegatesToBrowserAndReloadsRenderPage)
{
    // Arrange：init（load 已 stub，不会真实导航）
    obj->init();
    const int loadBefore = loadCount;

    // Act：页面若导航到外部地址（兜底路径）
    QMetaObject::invokeMethod(obj->page(), "urlChanged",
                              Q_ARG(QUrl, QUrl(QStringLiteral("https://example.org/away"))));

    // Assert：转系统浏览器 + reload 回渲染页
    EXPECT_EQ(openUrlCount, 1);
    EXPECT_EQ(lastOpenedUrl.toString(), QString("https://example.org/away"));
    EXPECT_EQ(loadCount, loadBefore + 1);
    EXPECT_EQ(lastLoadedUrl.toString(), QString("qrc:/editor/markdown/web/milkdown.html"));
}

TEST_F(MarkdownViewTest, UrlChanged_NonHttpScheme_StaysInRenderPage)
{
    // Arrange
    obj->init();
    const int loadBefore = loadCount;
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());

    // Act：file 导航（非白名单 scheme）
    QMetaObject::invokeMethod(obj->page(), "urlChanged",
                              Q_ARG(QUrl, QUrl::fromLocalFile(dir.path())));

    // Assert：既不转浏览器也不 reload（保持当前渲染页）
    EXPECT_EQ(openUrlCount, 0);
    EXPECT_EQ(loadCount, loadBefore);
}
