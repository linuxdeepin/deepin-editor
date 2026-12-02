// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

/*
 * PerformanceMonitor 单元测试
 *
 * 分支清单（来源：PerformanceMonitor 六个静态打点方法）
 * B1 : initializeAppStart/initializeAppFinish → 记录时间差并输出 POINT-01 startduration
 * B2 : closeAppStart/closeAppFinish           → POINT-02 closeduration
 * B3 : openFileStart/openFileFinish(file,size)→ POINT-04 filename/filesize/opentime
 * B4 : 构造函数                                → 无时钟读取，仅调试日志
 *
 * 用例映射：
 * - InitializeApp_StartThenFinish_RecordsPoint01Timestamps → B1
 * - CloseApp_StartThenFinish_RecordsPoint02Timestamps      → B2
 * - OpenFile_StartThenFinish_BuildsPoint04Info             → B3
 * - Constructor_NewInstance_NoClockAccess                  → B4
 *
 * 隔离（不依赖 debug/info 日志输出，见 task-1b84a8cf / task-7d4e671d）：
 * - QDateTime::currentDateTime 全部 stub 为固定队列时间；被测方法每个只读一次时钟，
 *   timeCalls 与 snapshot() 时间戳断言在任何 QT_LOGGING_RULES 配置下均确定成立
 *   （运行脚本会全局关闭 debug/info，经 qInstallMessageHandler 捕获日志文本断言
 *   会产生大面积假失败，已废弃该方式）；
 * - GRABPOINT 消息格式经纯函数 formatXxx() 直接断言，与日志是否输出解耦。
 */

#include <gtest/gtest.h>
#include "stubext.h"

#include "performancemonitor.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QStringList>
#include <QVector>

namespace {

QCoreApplication *ensureApp()
{
    if (!QCoreApplication::instance()) {
        static int argc = 1;
        static char argv0[] = "test_common2";
        static char *argv[2] = { argv0, nullptr };
        static QCoreApplication app(argc, argv);
        return &app;
    }
    return QCoreApplication::instance();
}

} // namespace

class PerformanceMonitorTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ensureApp();
        stub.clear();
        timeCalls = 0;
        timeQueue.clear();
        stub.set_lamda(static_cast<QDateTime (*)()>(&QDateTime::currentDateTime),
                       [this]() -> QDateTime {
                           ++timeCalls;
                           const qint64 ms = timeQueue.isEmpty() ? 0 : timeQueue.takeFirst();
                           return QDateTime::fromMSecsSinceEpoch(ms);
                       });
    }

    void TearDown() override
    {
        stub.clear();
    }

    // 压入一次固定时间：被测方法每个打点只读一次时钟（赋值与日志格式化复用同一时刻）
    void pushTime(qint64 ms)
    {
        timeQueue.append(ms);
    }

    stub_ext::StubExt stub;
    QVector<qint64> timeQueue;
    int timeCalls = 0;
};

// B1
TEST_F(PerformanceMonitorTest, InitializeApp_StartThenFinish_RecordsPoint01Timestamps)
{
    // Arrange: start=1000ms, finish=2000ms → duration 1000ms
    pushTime(1000);
    pushTime(2000);
    // Act
    PerformanceMonitor::initializeAppStart();
    PerformanceMonitor::initializeAppFinish();
    // Assert: 时间戳落点与时间差（与日志配置无关）
    const PerformanceMonitorSnapshot snap = PerformanceMonitor::snapshot();
    EXPECT_EQ(timeCalls, 2);
    EXPECT_EQ(snap.initializeAppStartMs, 1000);
    EXPECT_EQ(snap.initializeAppFinishMs, 2000);
    const qint64 duration = snap.initializeAppFinishMs - snap.initializeAppStartMs;
    EXPECT_EQ(duration, 1000);
    EXPECT_EQ(PerformanceMonitor::formatInitDuration(duration),
              QStringLiteral("[GRABPOINT] POINT-01 startduration=1000ms #(Init app time)"));
}

// B2
TEST_F(PerformanceMonitorTest, CloseApp_StartThenFinish_RecordsPoint02Timestamps)
{
    // Arrange: closeAppStart/closeAppFinish 各取一次当前时间 → duration 1500ms
    pushTime(3000);
    pushTime(4500);
    // Act
    PerformanceMonitor::closeAppStart();
    PerformanceMonitor::closeAppFinish();
    // Assert
    const PerformanceMonitorSnapshot snap = PerformanceMonitor::snapshot();
    EXPECT_EQ(timeCalls, 2);
    EXPECT_EQ(snap.closeAppStartMs, 3000);
    EXPECT_EQ(snap.closeAppFinishMs, 4500);
    const qint64 duration = snap.closeAppFinishMs - snap.closeAppStartMs;
    EXPECT_EQ(duration, 1500);
    EXPECT_EQ(PerformanceMonitor::formatCloseDuration(duration),
              QStringLiteral("[GRABPOINT] POINT-02 closeduration=1500ms #(Close app time)"));
}

// B3
TEST_F(PerformanceMonitorTest, OpenFile_StartThenFinish_BuildsPoint04Info)
{
    // Arrange: 2MB 文件，耗时 500ms
    pushTime(100000);
    pushTime(100500);
    // Act
    PerformanceMonitor::openFileStart();
    PerformanceMonitor::openFileFinish(QStringLiteral("test-doc.txt"), 2LL * 1024 * 1024);
    // Assert
    const PerformanceMonitorSnapshot snap = PerformanceMonitor::snapshot();
    EXPECT_EQ(timeCalls, 2);
    EXPECT_EQ(snap.openFileStartMs, 100000);
    EXPECT_EQ(snap.openFileFinishMs, 100500);
    const qint64 duration = snap.openFileFinishMs - snap.openFileStartMs;
    EXPECT_EQ(duration, 500);
    EXPECT_EQ(PerformanceMonitor::formatOpenFileInfo(QStringLiteral("test-doc.txt"),
                                                     2LL * 1024 * 1024, duration),
              QStringLiteral("[GRABPOINT] POINT-04 filename=test-doc.txt "
                             "filesize=2.000000M opentime=500ms #(Open file time)"));
}

// B4
TEST_F(PerformanceMonitorTest, Constructor_NewInstance_NoClockAccess)
{
    // Arrange/Act: 构造与析构不读时钟、不依赖任何外部资源
    {
        PerformanceMonitor monitor;
    }
    // Assert
    EXPECT_EQ(timeCalls, 0);
}
