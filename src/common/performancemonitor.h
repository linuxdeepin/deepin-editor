// SPDX-FileCopyrightText: 2019 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef PERFORMANCEMONITOR_H
#define PERFORMANCEMONITOR_H


#include <QTime>
#include <QDateTime>
#include <QDebug>

// 各打点最近一次时间戳的只读快照，仅供观测与 UT 断言使用（随每次打点覆盖）
struct PerformanceMonitorSnapshot
{
    qint64 initializeAppStartMs  = 0;
    qint64 initializeAppFinishMs = 0;
    qint64 closeAppStartMs       = 0;
    qint64 closeAppFinishMs      = 0;
    qint64 openFileStartMs       = 0;
    qint64 openFileFinishMs      = 0;
};

class PerformanceMonitor
{

public:
    explicit PerformanceMonitor();

    static void initializeAppStart();
    static void initializeAppFinish();
    static void closeAppStart();
    static void closeAppFinish();
    static void openFileStart();
    static void openFileFinish(const QString &strFileName, qint64 iFileSize);

    // 最近一次各打点的时间戳快照（不读时钟、不输出日志）
    static PerformanceMonitorSnapshot snapshot();

    // GRABPOINT 消息构造（纯函数，不输出日志）：打点格式回归与 UT 断言共用，
    // 避免用例依赖运行期 debug/info 日志开关
    static QString formatInitDuration(qint64 durationMs);
    static QString formatCloseDuration(qint64 durationMs);
    static QString formatOpenFileInfo(const QString &fileName, qint64 fileSizeBytes, qint64 openTimeMs);

private:
    Q_DISABLE_COPY(PerformanceMonitor)

    static qint64 initializeAppStartMs;
    static qint64 inittalizeApoFinishMs;
    static qint64 closeAppStartMs;
    static qint64 closeAppFinishMs;
    static qint64 openFileStartMs;
    static qint64 openFileFinishMs;
};

#endif // PERFORMANCEMONITOR_H
