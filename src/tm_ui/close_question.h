#pragma once

#include <tm_session/server_usage.h>

#include <QMessageBox>

class QCheckBox;

namespace opentm::tm_ui {

// Asked by the target manager and the debugger when their window closes while a console is connected.
class close_question : public QMessageBox {
    Q_OBJECT
public:
    enum class answer { stay, keep, disconnect };

    // program: its name for the title. preferences: where the answer can be changed later
    close_question(const server_usage& usage, const QString& program, const QString& preferences, QWidget* parent);

    answer ask();   // also stores it, if wanted

private:
    QPushButton* keep_     = nullptr;
    QPushButton* drop_     = nullptr;
    QCheckBox*   remember_ = nullptr;
};

} // namespace opentm::tm_ui
