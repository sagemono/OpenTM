#pragma once

#include <QIcon>
#include <QString>

namespace opentm::tm_ui {

// One of resources/icons, by its name without ".svg". Drawn from the vectors for every usual
// size, so that it is sharp at any display scale.
QIcon app_icon(const QString& name);

} // namespace opentm::tm_ui
