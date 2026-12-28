#include "save_text.h"

#include "app_prefs.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QRegularExpression>

namespace opentm::tm_ui {

QString save_text_as(QWidget* parent, const QString& text, const QString& suggested_name) {
    const auto tr = [](const char* s) { return QCoreApplication::translate("save_text", s); };

    QString name = suggested_name;
    name.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_.-]")), QStringLiteral("_"));
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    const QString suggested = QDir(last_save_dir()).filePath(QStringLiteral("%1-%2.log").arg(name, stamp));

    const auto path = QFileDialog::getSaveFileName(parent, tr("Save Log"), suggested, tr("Log files (*.log *.txt);;All files (*.*)"));
    if (path.isEmpty()) return {};
    set_last_save_dir(QFileInfo(path).absolutePath());

    QFile f(path);
    const auto bytes = text.toUtf8();
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text) || f.write(bytes) < 0 || !f.flush()) {
        return tr("Could not write %1").arg(path);
    }
    return tr("Saved %1").arg(path);
}

} // namespace opentm::tm_ui
