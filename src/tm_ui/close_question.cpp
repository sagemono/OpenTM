#include "close_question.h"

#include "app_prefs.h"

#include <QCheckBox>
#include <QPushButton>

namespace opentm::tm_ui {

close_question::close_question(const server_usage& usage, const QString& program, const QString& preferences, QWidget* parent)
    : QMessageBox(QMessageBox::Question, tr("Close %1").arg(program),
                  usage.consoles.size() == 1 ? tr("%1 is still connected. Keep the connection in the background?").arg(usage.consoles.front())
                                             : tr("%1 are still connected. Keep the connections in the background?").arg(usage.consoles.join(QStringLiteral(", "))),
                  QMessageBox::Cancel, parent)
{
    auto info = tr("If you keep it, OpenTM stays in the tray, and no other tool can connect to the console.");
    if (usage.others > 0) info += QStringLiteral("\n\n") + tr("Other programs, such as the debugger, use OpenTM right now. Disconnecting cuts them off.");
    setInformativeText(info);
    keep_ = addButton(tr("Keep Connected"), QMessageBox::AcceptRole);
    drop_ = addButton(tr("Disconnect and Exit"), QMessageBox::DestructiveRole);
    setDefaultButton(keep_);
    remember_ = new QCheckBox(tr("Don't ask again (can be changed in %1)").arg(preferences), this);
    setCheckBox(remember_);
}

close_question::answer close_question::ask() {
    exec();
    const auto a = clickedButton() == drop_ ? answer::disconnect : clickedButton() == keep_ ? answer::keep : answer::stay;
    if (a != answer::stay && remember_->isChecked()) set_on_close(a == answer::disconnect ? close_preference::disconnect : close_preference::keep);
    return a;
}

} // namespace opentm::tm_ui
