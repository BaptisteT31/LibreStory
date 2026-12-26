// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QObject>
#include <QVariantList>

namespace librestory {

// The languages of the interface. Each file in the folder languages is one of them,
// built into the program, so a new file needs no change here.
class Languages : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList list READ list CONSTANT) // code and name, each in its own language
    Q_PROPERTY(QString chosen READ chosen WRITE choose NOTIFY changed) // empty follows the computer
    Q_PROPERTY(QString current READ current NOTIFY changed)
public:
    using QObject::QObject;
    static QVariantList list();
    static QString chosen();
    static QString current();
    void choose(const QString& code); // and shows it at once
    static void start(); // before the window is made
Q_SIGNALS:
    void changed();
};

} // namespace librestory
