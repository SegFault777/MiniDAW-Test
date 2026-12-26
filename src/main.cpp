// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QIcon>
#include "LogoQt.h"
#include "MainWindow.h"
#include "Theme.h"
#include "Translator.h"

#ifndef MINIDAW_VERSION
#define MINIDAW_VERSION "0.14"
#endif

/// Portable mode (Linux): when a file "MiniDAW.portable" lies next to the program, the settings, the autosaves and everything else the program
/// keeps go into the "data" folder beside it instead of the home folder. Qt finds them through the XDG variables, which are set before it starts.
static void applyPortableMode() {
#if defined(Q_OS_LINUX)
    const QString dir = QFileInfo(QFileInfo(QStringLiteral("/proc/self/exe")).canonicalFilePath()).absolutePath();
    if (dir.isEmpty() || !QFileInfo::exists(dir + QStringLiteral("/MiniDAW.portable"))) return;
    const QString data = dir + QStringLiteral("/data");
    for (const char* sub : {"config", "share", "cache"}) QDir().mkpath(data + QLatin1Char('/') + QLatin1String(sub));
    qputenv("XDG_CONFIG_HOME", QFile::encodeName(data + QStringLiteral("/config")));
    qputenv("XDG_DATA_HOME", QFile::encodeName(data + QStringLiteral("/share")));
    qputenv("XDG_CACHE_HOME", QFile::encodeName(data + QStringLiteral("/cache")));
#endif
}

int main(int argc, char** argv) {
    applyPortableMode();
    QApplication app(argc, argv);
    app.setApplicationName("MiniDAW");
    app.setApplicationVersion(MINIDAW_VERSION);
    app.setOrganizationName("MiniDAW");
    app.setWindowIcon(QIcon(logoPixmap(logo::kIcon)));
    theme::apply(app);
    // The language must be installed before any widget is created so that every tr() call sees it.
    i18n::install(QSettings().value("ui/language", "auto").toString());

    MainWindow w;
    w.resize(1400, 840);
    w.show();
    // A project path passed on the command line (for example by the file association) is opened directly.
    if (argc > 1) w.openProject(QString::fromLocal8Bit(argv[1]));
    return app.exec();
}
