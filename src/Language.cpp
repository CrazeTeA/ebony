#include "Language.hpp"
#include <QCoreApplication>
#include <QLibraryInfo>
#include <QLocale>
#include <QTranslator>

namespace mango::i18n {
    namespace {
        QString g_choice = QStringLiteral("auto");
    }

    QString choice() { return g_choice; }

    void install(const QString &choiceIn) {
        g_choice = choiceIn.isEmpty() ? QStringLiteral("auto") : choiceIn;
        QString code = g_choice;
        if (code == QLatin1String("auto")) {
            code = QLocale::system().name().section(QLatin1Char('_'), 0, 0); // "uk_UA" -> "uk"
        }
        if (code == QLatin1String("en")) {
            return; // the source language of the strings
        }
        auto *app = new QTranslator(qApp);
        if (!app->load(QStringLiteral(":/i18n/ebony_") + code + QStringLiteral(".qm"))) {
            delete app; // no translation for this language: English
            return;
        }
        QCoreApplication::installTranslator(app);
        // The texts of Qt itself (buttons of dialogs, the file dialog), if the system has them.
        auto *qt = new QTranslator(qApp);
        if (qt->load(QStringLiteral("qtbase_") + code, QLibraryInfo::path(QLibraryInfo::TranslationsPath))) {
            QCoreApplication::installTranslator(qt);
        } else {
            delete qt;
        }
    }
} // namespace mango::i18n