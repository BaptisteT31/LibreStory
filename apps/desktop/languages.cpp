// SPDX-License-Identifier: GPL-3.0-only
#include "apps/desktop/languages.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QLocale>
#include <QQmlEngine>
#include <QSettings>
#include <QTranslator>
#include <algorithm>

namespace librestory {
namespace {

QString key() { return QStringLiteral("window/language"); }

QStringList codes() {
    QStringList found;
    for (const QString& file : QDir(QStringLiteral(":/languages")).entryList({QStringLiteral("librestory_*.qm")}, QDir::Files, QDir::Name))
        found.push_back(file.sliced(11).chopped(3));
    return found;
}

// The first language of the computer that is there, also for another country: fr_CA gets fr.
QString usual() {
    const QStringList there = codes();
    for (QString wanted : QLocale::system().uiLanguages()) {
        wanted.replace(QLatin1Char('-'), QLatin1Char('_'));
        for (; !wanted.isEmpty(); wanted = wanted.left(std::max<qsizetype>(wanted.lastIndexOf(QLatin1Char('_')), 0)))
            if (there.contains(wanted)) return wanted;
    }
    return QStringLiteral("en");
}

void install() {
    static QTranslator* translator = nullptr;
    if (translator) QCoreApplication::removeTranslator(translator);
    else translator = new QTranslator(QCoreApplication::instance());
    // The text in the program is English, which stays where a translation has a gap.
    if (translator->load(QStringLiteral(":/languages/librestory_%1.qm").arg(Languages::current()))) QCoreApplication::installTranslator(translator);
}

} // namespace

QVariantList Languages::list() {
    QVariantList all;
    for (const QString& code : codes()) {
        const QLocale locale(code);
        QString name = code == QStringLiteral("en") ? QStringLiteral("English") : code.contains(QLatin1Char('_')) ? QStringLiteral("%1 (%2)").arg(locale.nativeLanguageName(), locale.nativeTerritoryName()) : locale.nativeLanguageName();
        name = locale.toUpper(name.left(1)) + name.sliced(1);
        all.push_back(QVariantMap{{QStringLiteral("code"), code}, {QStringLiteral("name"), name}});
    }
    return all;
}

QString Languages::chosen() {
    const QString code = QSettings().value(key()).toString();
    return codes().contains(code) ? code : QString();
}

QString Languages::current() {
    const QString code = chosen();
    return code.isEmpty() ? usual() : code;
}

void Languages::choose(const QString& code) {
    if (code.isEmpty()) QSettings().remove(key());
    else QSettings().setValue(key(), code);
    install();
    if (auto* engine = qmlEngine(this)) engine->retranslate();
    Q_EMIT changed();
}

void Languages::start() { install(); }

} // namespace librestory
