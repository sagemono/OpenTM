#include "tty_panel.h"

#include <tm_core/tty_stream.h>

#include <QComboBox>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSettings>
#include <QTextCursor>
#include <QVBoxLayout>

namespace opentm::tm_ui {

namespace {

constexpr int stream_program = -1;   // PPU, PPU (STDERR) and SPU
constexpr int stream_all     = -2;
constexpr qsizetype max_length = 2'000'000;

} // namespace

tty_panel::tty_panel(QWidget* parent) : QWidget(parent) {
    streams_ = new QComboBox(this);
    streams_->setToolTip(tr("Which streams to show. The stdout of a PSL1GHT program arrives as PPU (STDERR), its stderr as SPU."));
    streams_->addItem(tr("Program (PPU, PPU stderr, SPU)"), stream_program);
    streams_->addItem(tr("Everything"), stream_all);
    for (std::uint8_t s = 0; s < opentm::tm_core::tty_stream_count; ++s) {
        const auto name = opentm::tm_core::tty_stream_name(s);
        streams_->addItem(QString::fromLatin1(name.data(), static_cast<qsizetype>(name.size())), static_cast<int>(s));
    }
    const int row = streams_->findData(QSettings().value(QStringLiteral("debugger/tty_stream"), stream_program).toInt());
    streams_->setCurrentIndex(row < 0 ? 0 : row);
    connect(streams_, &QComboBox::currentIndexChanged, this, [this] {
        QSettings().setValue(QStringLiteral("debugger/tty_stream"), streams_->currentData());
        show_again();
    });
    auto* clear_btn = new QPushButton(tr("Clear"), this);
    connect(clear_btn, &QPushButton::clicked, this, &tty_panel::clear);

    view_ = new QPlainTextEdit(this);
    view_->setReadOnly(true);
    view_->setUndoRedoEnabled(false);
    view_->setLineWrapMode(QPlainTextEdit::NoWrap);
    view_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    view_->setMaximumBlockCount(20000);
    view_->setPlaceholderText(tr("What the program prints appears here."));

    auto* row_layout = new QHBoxLayout;
    row_layout->addWidget(new QLabel(tr("Show"), this));
    row_layout->addWidget(streams_);
    row_layout->addStretch(1);
    row_layout->addWidget(clear_btn);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addLayout(row_layout);
    layout->addWidget(view_);
}

bool tty_panel::shows(std::uint8_t stream) const {
    const int wanted = streams_->currentData().toInt();
    if (wanted == stream_all) return true;
    if (wanted == stream_program) return stream >= 0x02 && stream <= 0x04;
    return wanted == stream;
}

void tty_panel::append(std::uint8_t stream, const QString& text) {
    auto clean = text;
    clean.remove(QLatin1Char('\r')).remove(QChar(0));
    if (clean.isEmpty()) return;

    pieces_.append({stream, clean});
    length_ += clean.size();
    while (length_ > max_length && pieces_.size() > 1) length_ -= pieces_.takeFirst().text.size();

    if (shows(stream)) show_text(clean);
}

void tty_panel::show_text(const QString& text) {
    // follow the output, but not away from what somebody has scrolled up to
    auto* bar = view_->verticalScrollBar();
    const bool at_end = bar->value() >= bar->maximum();
    const int  was_at = bar->value();
    // a cursor of its own, to leave a selection alone
    QTextCursor cursor(view_->document());
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(text);
    bar->setValue(at_end ? bar->maximum() : was_at);
}

void tty_panel::show_again() {
    QString text;
    for (const auto& p : pieces_) {
        if (shows(p.stream)) text += p.text;
    }
    view_->setPlainText(text);
    view_->verticalScrollBar()->setValue(view_->verticalScrollBar()->maximum());
}

void tty_panel::clear() {
    pieces_.clear();
    length_ = 0;
    view_->clear();
}

} // namespace opentm::tm_ui
