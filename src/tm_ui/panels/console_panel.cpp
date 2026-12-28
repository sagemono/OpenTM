#include "console_panel.h"

#include "../app_prefs.h"
#include "../find_dialog.h"

#include <QAction>
#include <QColor>
#include <QDateTime>
#include <QFont>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QIcon>
#include <QLineEdit>
#include <QList>
#include <QMenu>
#include <QMetaMethod>
#include <QPlainTextEdit>
#include <QPoint>
#include <QPushButton>
#include <QScrollBar>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStringLiteral>
#include <QTabWidget>
#include <QTextBlock>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextEdit>
#include <QVBoxLayout>

#include <algorithm>

namespace opentm::tm_ui {

namespace {

void highlight_matches(QPlainTextEdit* view, const QString& needle) {
    if (!view) return;
    QList<QTextEdit::ExtraSelection> selections;
    if (!needle.isEmpty()) {
        QTextCharFormat fmt;
        fmt.setBackground(QColor(255, 230, 0, 120));
        fmt.setForeground(QColor(0, 0, 0));
        QTextCursor cursor(view->document());
        while (true) {
            cursor = view->document()->find(needle, cursor);
            if (cursor.isNull()) break;
            QTextEdit::ExtraSelection sel;
            sel.cursor = cursor;
            sel.format = fmt;
            selections.append(sel);
        }
    }
    view->setExtraSelections(selections);
}

int blocks_for_kb(int kb) {
    constexpr int kAssumedBytesPerLine = 64;
    const int blocks = (kb * 1024) / kAssumedBytesPerLine;
    return blocks < 1000 ? 1000 : blocks;
}

QFont console_font() {
    const auto family = console_font_family();
    // a missing one would be replaced by a font that is not monospaced
    QFont f = QFontDatabase::hasFamily(family) ? QFont(family) : QFontDatabase::systemFont(QFontDatabase::FixedFont);
    f.setPointSize(console_font_point_size());
    return f;
}

} // namespace

console_panel::console_panel(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    filter_ = new QLineEdit(this);
    filter_->setPlaceholderText(tr("Filter (highlights matches) - Ctrl+F to search"));
    filter_->setClearButtonEnabled(true);

    auto* find_sc = new QShortcut(QKeySequence::Find, this);
    find_sc->setContext(Qt::WidgetWithChildrenShortcut);
    connect(find_sc, &QShortcut::activated, this, &console_panel::focus_find);

    auto* clear_btn = new QPushButton(tr("Clear"), this);
    clear_btn->setToolTip(tr("Clear all tabs"));
    clear_btn->setAutoDefault(false);
    connect(clear_btn, &QPushButton::clicked, this, &console_panel::clear);
    auto* top = new QHBoxLayout;
    top->addWidget(filter_, 1);
    top->addWidget(clear_btn);

    tabs_ = new QTabWidget(this);
    tabs_->setDocumentMode(true);
    tabs_->setTabPosition(QTabWidget::North);

    layout->addLayout(top);
    layout->addWidget(tabs_);

    connect(filter_, &QLineEdit::textChanged, this, [this](const QString& s) {
        if (auto* v = qobject_cast<QPlainTextEdit*>(tabs_->currentWidget()))
            highlight_matches(v, s);
    });
    connect(tabs_, &QTabWidget::currentChanged, this, [this](int) {
        if (auto* v = qobject_cast<QPlainTextEdit*>(tabs_->currentWidget()))
            highlight_matches(v, filter_->text());
        emit channel_changed(current_channel_name());
    });

    set_channels(default_tty_channels());
}

// Not by the signals of the scroll bar alone: the view does not send them when it moves to a match of a search.
bool console_panel::channel_view::at_end() const {
    const auto* bar = view->verticalScrollBar();
    return bar->value() >= bar->maximum() || bar->value() == end;
}

console_panel::~console_panel() {
    drop_views();   // the tabs go after the members, and still tell about it
}

void console_panel::drop_views() {
    const QSignalBlocker quiet(tabs_);
    for (auto& cv : views_) {
        if (cv.view) cv.view->verticalScrollBar()->disconnect(this);
    }
    views_.clear();
    while (tabs_->count() > 0) {
        QWidget* w = tabs_->widget(0);
        tabs_->removeTab(0);
        delete w;
    }
}

void console_panel::set_channels(const QVector<tty_channel>& channels) {
    drop_views();
    channels_ = channels;
    routes_.clear();
    views_.resize(channels_.size());
    for (int i = 0; i < channels_.size(); ++i) {
        if (channels_[i].enabled) add_view(i);
        for (std::uint8_t stream : channels_[i].streams) routes_[stream].push_back(i);
    }
}

void console_panel::add_view(int channel_index) {
    const tty_channel& c = channels_[channel_index];
    auto* view = new QPlainTextEdit(tabs_);
    view->setReadOnly(true);
    view->setUndoRedoEnabled(false);
    view->setMaximumBlockCount(blocks_for_kb(c.buffer_kb));
    view->setFont(console_font());
    view->setLineWrapMode(c.word_wrap ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
    install_context_menu(view);
    views_[channel_index] = {view, true, 0};

    // A tab in the background only gets its size when it is shown, so the range can change long after the text.
    auto* bar = view->verticalScrollBar();
    connect(bar, &QScrollBar::valueChanged, this, [this, channel_index, bar](int value) {
        views_[channel_index].end = value >= bar->maximum() ? value : -1;
    });
    connect(bar, &QScrollBar::rangeChanged, this, [this, channel_index, bar](int, int max) {
        if (!views_[channel_index].at_end()) return;
        bar->setValue(max);
        views_[channel_index].end = max;
    });

    // in the order of the channels, also when it comes up later
    const auto before = std::count_if(views_.cbegin(), views_.cbegin() + channel_index, [](const channel_view& v) { return v.view != nullptr; });
    const int tab = tabs_->insertTab(static_cast<int>(before), view, c.name);
    tabs_->setTabToolTip(tab, c.hint);
}

bool console_panel::show_channel(const QString& name) {
    for (int i = 0; i < channels_.size(); ++i) {
        if (channels_[i].name != name) continue;
        if (!views_[i].view) add_view(i);
        tabs_->setCurrentWidget(views_[i].view);
        return true;
    }
    return false;
}

void console_panel::append_stream(std::uint8_t stream, const QString& text) {
    append_stream_at(stream, text, QDateTime::currentDateTime());
}

void console_panel::append_stream_at(std::uint8_t stream, const QString& text, const QDateTime& when) {
    const auto it = routes_.constFind(stream);
    if (it == routes_.constEnd()) return;   // nothing listening
    const QString clean = with_plain_line_ends(stream, text);
    if (clean.isEmpty()) return;
    for (int idx : *it) append_to(idx, clean, when);
}

// "\r\n" is one line end, also when it comes in two pieces, and a "\r" alone is one too: progress that a program prints over itself.
QString console_panel::with_plain_line_ends(std::uint8_t stream, const QString& text) {
    QString out;
    out.reserve(text.size());
    bool after_cr = after_cr_.contains(stream);
    for (const QChar ch : text) {
        if (ch.isNull()) continue;
        if (ch == QLatin1Char('\r')) {
            out += QLatin1Char('\n');
        } else if (ch != QLatin1Char('\n') || !after_cr) {
            out += ch;
        }
        after_cr = ch == QLatin1Char('\r');
    }
    if (after_cr) after_cr_.insert(stream);
    else          after_cr_.remove(stream);
    return out;
}

void console_panel::append_to(int channel_index, const QString& text, const QDateTime& when) {
    if (channel_index < 0 || channel_index >= views_.size()) return;
    if (!views_[channel_index].view) add_view(channel_index);
    channel_view& cv = views_[channel_index];
    const tty_channel& c = channels_[channel_index];

    QString out = text;
    if (c.timestamps) {
        const QString stamp = c.date_in_timestamp ? when.toString(QStringLiteral("[yyyy-MM-dd HH:mm:ss.zzz] ")) : when.toString(QStringLiteral("[HH:mm:ss.zzz] "));

        QString stamped;
        stamped.reserve(out.size() + stamp.size() * 2);
        for (const QChar ch : out) {
            if (cv.at_line_start && ch != QLatin1Char('\n')) {
                stamped += stamp;
                cv.at_line_start = false;
            }
            stamped += ch;
            if (ch == QLatin1Char('\n')) cv.at_line_start = true;
        }
        out = stamped;
    } else {
        cv.at_line_start = out.endsWith(QLatin1Char('\n'));
    }

    auto* bar = cv.view->verticalScrollBar();
    const bool follow = cv.at_end();
    // A full view drops its oldest lines, so stay at the text and not at the number of the line.
    // The value of the scroll bar counts lines as they are shown: a wrapped one is several.
    const auto* doc = cv.view->document();
    const QTextBlock top = doc->findBlockByLineNumber(bar->value());
    const int  top_at   = top.isValid() ? top.position() : 0;
    const int  into_top = top.isValid() ? bar->value() - top.firstLineNumber() : 0;
    const int  size     = doc->characterCount();
    const auto selected = cv.view->textCursor();
    const bool grows = selected.hasSelection() && selected.selectionEnd() == cv.view->document()->characterCount() - 1;

    // a cursor of its own, to leave a selection alone
    QTextCursor cursor(cv.view->document());
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(out);

    if (grows) {   // a selection up to the end would take in the new text
        auto keep = cv.view->textCursor();
        const int from = keep.selectionStart();
        const int to   = std::max<int>(from, cv.view->document()->characterCount() - 1 - static_cast<int>(out.size()));
        keep.setPosition(from);
        keep.setPosition(to, QTextCursor::KeepAnchor);
        cv.view->setTextCursor(keep);
    }
    if (follow) {
        bar->setValue(bar->maximum());
    } else {
        const int dropped = size + static_cast<int>(out.size()) - doc->characterCount();
        // to the oldest line if the one at the top is gone
        bar->setValue(top_at < dropped ? 0 : doc->findBlock(top_at - dropped).firstLineNumber() + into_top);
    }
    cv.end = follow ? bar->value() : -1;
}

void console_panel::clear() {
    for (auto& cv : views_) {
        if (cv.view) cv.view->clear();
        cv.at_line_start = true;
        cv.end = 0;
    }
}

QPlainTextEdit* console_panel::current_view() const {
    return tabs_ ? qobject_cast<QPlainTextEdit*>(tabs_->currentWidget()) : nullptr;
}

void console_panel::clear_current() {
    auto* v = current_view();
    if (!v) return;
    v->clear();
    for (int i = 0; i < views_.size(); ++i) {
        if (views_[i].view == v) { views_[i].at_line_start = true; views_[i].end = 0; break; }
    }
}

QString console_panel::current_channel_name() const {
    return tabs_ && tabs_->currentIndex() >= 0 ? tabs_->tabText(tabs_->currentIndex()) : QString();
}

QString console_panel::current_text() const {
    auto* v = current_view();
    return v ? v->toPlainText() : QString();
}

void console_panel::apply_font_from_prefs() {
    const QFont f = console_font();
    for (auto& cv : views_) {
        if (cv.view) cv.view->setFont(f);
    }
}

void console_panel::focus_find() {
    if (!find_) {
        // resolved lazily so it follows whichever channel tab is in front
        find_ = new find_dialog([this] { return current_view(); }, this);
    }
    auto* v = current_view();
    find_->focus_input(v ? v->textCursor().selectedText() : QString());
}

void console_panel::install_context_menu(QPlainTextEdit* view) {
    view->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(view, &QPlainTextEdit::customContextMenuRequested, this,
            [this, view](const QPoint& pos) {
        // start from the built-in menu so copy / select-all / undo stay put
        QMenu* menu = view->createStandardContextMenu(view->mapToGlobal(pos));
        menu->addSeparator();

        // setShortcut rather than the addAction overload that takes one:
        // that overload is Qt 6.3, and the release bundle is built against
        // the oldest Qt we support.
        auto* find = menu->addAction(tr("&Find..."), this, &console_panel::focus_find);
        find->setShortcut(QKeySequence::Find);
        find->setIcon(QIcon(QStringLiteral(":/icons/folder_explore.bmp")));

        auto* clear_this = menu->addAction(tr("C&lear \"%1\"").arg(current_channel_name()), this, &console_panel::clear_current);
        clear_this->setIcon(QIcon(QStringLiteral(":/icons/delete.bmp")));

        menu->addAction(tr("Clear &All Channels"), this, &console_panel::clear);
        menu->addSeparator();
        if (isSignalConnected(QMetaMethod::fromSignal(&console_panel::save_requested))) {
            menu->addAction(tr("&Save Channel to File..."), this, [this] { emit save_requested(); });
        }
        if (isSignalConnected(QMetaMethod::fromSignal(&console_panel::settings_requested))) {
            menu->addAction(tr("&Console Settings..."), this, [this] { emit settings_requested(); });
        }

        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->popup(view->mapToGlobal(pos));
    });
}

} // namespace opentm::tm_ui
