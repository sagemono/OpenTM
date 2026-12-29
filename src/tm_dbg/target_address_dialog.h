#pragma once

#include <tm_session/target_record.h>

#include <QDialog>

#include <optional>

class QComboBox;
class QLineEdit;
class QPushButton;

namespace opentm::tm_ui {

// For a console that is not stored in the target manager.
class target_address_dialog : public QDialog {
    Q_OBJECT
public:
    explicit target_address_dialog(QWidget* parent = nullptr);

    std::optional<target_record> target() const;   // nullopt while the address makes no sense

private:
    QLineEdit*   address_ = nullptr;
    QComboBox*   type_    = nullptr;
    QPushButton* ok_      = nullptr;
};

} // namespace opentm::tm_ui
