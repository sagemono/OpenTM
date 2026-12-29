#include "target_address_dialog.h"

#include <tm_core/target_type.h>
#include <tm_session/target_address.h>

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QPushButton>

namespace opentm::tm_ui {

using opentm::tm_core::target_type;

target_address_dialog::target_address_dialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(tr("Other Address"));
    auto* form = new QFormLayout(this);

    address_ = new QLineEdit(this);
    address_->setMinimumWidth(260);
    address_->setPlaceholderText(tr("10.0.0.231 or 10.0.0.231:1000"));
    form->addRow(tr("&Address:"), address_);

    type_ = new QComboBox(this);
    type_->addItem(tr("DECR devkit"), static_cast<int>(target_type::decr_tcp));
    type_->addItem(tr("DEX console"), static_cast<int>(target_type::cfw_dex));
    type_->setToolTip(tr("DECR devkits listen on port 8530, debug stations and consoles on DEX firmware on port 1000"));
    form->addRow(tr("&Type:"), type_);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    ok_ = buttons->button(QDialogButtonBox::Ok);
    ok_->setText(tr("Select"));
    ok_->setEnabled(false);
    form->addRow(buttons);

    connect(address_, &QLineEdit::textChanged, this, [this](const QString& text) {
        const auto address = parse_target_address(text);
        ok_->setEnabled(address.has_value());
        if (!address) return;
        const int row = type_->findData(static_cast<int>(opentm::tm_core::target_type_for_port(address->port)));
        if (row >= 0) type_->setCurrentIndex(row);
    });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

std::optional<target_record> target_address_dialog::target() const {
    const auto address = parse_target_address(address_->text());
    if (!address) return std::nullopt;
    target_record r;
    r.type = static_cast<target_type>(type_->currentData().toInt());
    r.host = address->host;
    r.port = address->port != 0 ? address->port : opentm::tm_core::default_deci3_port(r.type);
    // with the port in it, so it cannot collide with a session for the same console on another port
    r.name = format_target_address(r.host, r.port);
    r.id   = r.name;
    return r;
}

} // namespace opentm::tm_ui
