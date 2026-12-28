#pragma once

#include <QIcon>

namespace opentm::tm_ui {

enum class run_icon { resume, halt, step_over, step_into, step_out, breakpoint, attach, detach, load, symbols, reset };

// Drawn rather than loaded, so that they are sharp at any display scale.
QIcon make_run_icon(run_icon what);

} // namespace opentm::tm_ui
