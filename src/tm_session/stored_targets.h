#pragma once

#include "target_record.h"

#include <QList>
#include <QVariant>

class QSettings;

namespace opentm::tm_ui {

// The targets the target manager keeps in its settings. The debugger only reads them.
QString       new_target_id();
QVariant      to_variant(const target_record& r);
target_record from_variant(const QVariant& v);   // gives a target from before there were ids a new one

QList<target_record> read_targets(QSettings& s, bool* without_id = nullptr);   // sets it if one had no id yet
QList<target_record> attachable_targets(QSettings& s);   // without core dumps, and those that have no address
void                 write_targets(QSettings& s, const QList<target_record>& records);

} // namespace opentm::tm_ui
