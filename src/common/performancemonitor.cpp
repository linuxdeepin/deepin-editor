// SPDX-FileCopyrightText: 2019 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ddlog.h"
#include "performancemonitor.h"
#include <QDebug>

const QString LOG_FLAG = "[PerformanceMonitor]";

const QString GRAB_POINT_INIT_APP_TIME  = "[GRABPOINT] POINT-01";
const QString GRAB_POINT_CLOSE_APP_TIME = "[GRABPOINT] POINT-02";
const QString GRAB_POINT_OPEN_FILE_TIME = "[GRABPOINT] POINT-04";

qint64 PerformanceMonitor::initializeAppStartMs  = 0;
qint64 PerformanceMonitor::inittalizeApoFinishMs = 0;
qint64 PerformanceMonitor::closeAppStartMs       = 0;
qint64 PerformanceMonitor::closeAppFinishMs      = 0;
qint64 PerformanceMonitor::openFileStartMs       = 0;
qint64 PerformanceMonitor::openFileFinishMs      = 0;

PerformanceMonitor::PerformanceMonitor()
{
    qCDebug(appLog) << "PerformanceMonitor instance created";
}

// 注意：各打点方法只读一次时钟（赋值与日志格式化复用同一时刻），
// 保证行为与断言不随日志开关（QT_LOGGING_RULES）变化
void PerformanceMonitor::initializeAppStart()
{
    QDateTime current = QDateTime::currentDateTime();
    qCDebug(appLog) << qPrintable(LOG_FLAG)
             << current.toString(Qt::ISODateWithMs)
             << "start to initialize app";
    initializeAppStartMs = current.toMSecsSinceEpoch();
    qCDebug(appLog) << "Application start timestamp recorded:" << initializeAppStartMs;
}

void PerformanceMonitor::initializeAppFinish()
{
    QDateTime current = QDateTime::currentDateTime();
    qCDebug(appLog) << qPrintable(LOG_FLAG)
             << current.toString(Qt::ISODateWithMs)
             << " finish to initialize app";

    inittalizeApoFinishMs = current.toMSecsSinceEpoch();
    qint64 time = inittalizeApoFinishMs - initializeAppStartMs;
    qCInfo(appLog) << qPrintable(formatInitDuration(time));
}

void PerformanceMonitor::closeAppStart()
{
    QDateTime current = QDateTime::currentDateTime();
    closeAppStartMs = current.toMSecsSinceEpoch();
    qCDebug(appLog) << "Application close process started, timestamp:" << closeAppStartMs;
}

void PerformanceMonitor::closeAppFinish()
{
    QDateTime current = QDateTime::currentDateTime();
    qCDebug(appLog) << qPrintable(LOG_FLAG)
             << current.toString(Qt::ISODateWithMs)
             << " finish to close app";

    closeAppFinishMs = current.toMSecsSinceEpoch();
    qint64 time = closeAppFinishMs - closeAppStartMs;
    qCInfo(appLog) << qPrintable(formatCloseDuration(time));
}

void PerformanceMonitor::openFileStart()
{
    QDateTime current = QDateTime::currentDateTime();
    qCDebug(appLog) << qPrintable(LOG_FLAG)
             << current.toString(Qt::ISODateWithMs)
             << "start to open file";
    openFileStartMs = current.toMSecsSinceEpoch();
}

void PerformanceMonitor::openFileFinish(const QString &strFileName, qint64 iFileSize)
{
    QDateTime current = QDateTime::currentDateTime();
    qCDebug(appLog) << qPrintable(LOG_FLAG)
             << current.toString(Qt::ISODateWithMs)
             << " finish to open file";

    openFileFinishMs = current.toMSecsSinceEpoch();
    qint64 time = openFileFinishMs - openFileStartMs;
    qCInfo(appLog) << qPrintable(formatOpenFileInfo(strFileName, iFileSize, time));
}

PerformanceMonitorSnapshot PerformanceMonitor::snapshot()
{
    PerformanceMonitorSnapshot snap;
    snap.initializeAppStartMs  = initializeAppStartMs;
    snap.initializeAppFinishMs = inittalizeApoFinishMs;
    snap.closeAppStartMs       = closeAppStartMs;
    snap.closeAppFinishMs      = closeAppFinishMs;
    snap.openFileStartMs       = openFileStartMs;
    snap.openFileFinishMs      = openFileFinishMs;
    return snap;
}

QString PerformanceMonitor::formatInitDuration(qint64 durationMs)
{
    return QStringLiteral("%1 startduration=%2ms #(Init app time)")
            .arg(GRAB_POINT_INIT_APP_TIME)
            .arg(durationMs);
}

QString PerformanceMonitor::formatCloseDuration(qint64 durationMs)
{
    return QStringLiteral("%1 closeduration=%2ms #(Close app time)")
            .arg(GRAB_POINT_CLOSE_APP_TIME)
            .arg(durationMs);
}

QString PerformanceMonitor::formatOpenFileInfo(const QString &fileName, qint64 fileSizeBytes, qint64 openTimeMs)
{
    const float fFilesize = fileSizeBytes;
    return QStringLiteral("%1 filename=%2 filesize=%3M opentime=%4ms #(Open file time)")
            .arg(GRAB_POINT_OPEN_FILE_TIME)
            .arg(fileName)
            .arg(QString::number(fFilesize / (1024 * 1024), 'f', 6))
            .arg(openTimeMs);
}
