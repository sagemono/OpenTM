#pragma once

#include <QString>

class QWidget;

namespace opentm::tm_ui {

// Asks for a file and writes the text to it. Returns what to tell the user, empty if they cancelled.
QString save_text_as(QWidget* parent, const QString& text, const QString& suggested_name);

} // namespace opentm::tm_ui
