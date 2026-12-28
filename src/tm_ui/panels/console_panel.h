#pragma once

#include "../tty_channel.h"

#include <QDateTime>
#include <QHash>
#include <QSet>
#include <QVector>
#include <QWidget>
#include <QString>

#include <cstdint>

class QLineEdit;
class QPlainTextEdit;
class QTabWidget;

namespace opentm::tm_ui {

class find_dialog;

// What the console and its programs print, one tab per channel. Used by the target manager and the debugger.
class console_panel : public QWidget {
    Q_OBJECT
public:
    explicit console_panel(QWidget* parent = nullptr);
    ~console_panel() override;

    void set_channels(const QVector<tty_channel>& channels);

    const QVector<tty_channel>& channels() const { return channels_; }

signals:
    // the menu only has the entries that somebody is connected to
    void save_requested();
    void settings_requested();
    void channel_changed(const QString& name);

public slots:
    void append_stream(std::uint8_t stream, const QString& text);
    void clear();

public:
    void append_stream_at(std::uint8_t stream, const QString& text, const QDateTime& when);
    void clear_current();
    bool show_channel(const QString& name);   // false if there is none of that name
    void apply_font_from_prefs();
    void focus_find();
    QString current_channel_name() const;
    QString current_text() const;

private:
    struct channel_view {
        QPlainTextEdit* view = nullptr;
        bool at_line_start = true;
        int  end = 0;   // where the end was when the view was last there, -1 after scrolling up

        bool at_end() const;
    };

    void add_view(int channel_index);
    void drop_views();
    QString with_plain_line_ends(std::uint8_t stream, const QString& text);
    void append_to(int channel_index, const QString& text, const QDateTime& when);
    void install_context_menu(QPlainTextEdit* view);
    QPlainTextEdit* current_view() const;

    QLineEdit*            filter_ = nullptr;
    find_dialog*          find_   = nullptr;
    QTabWidget*           tabs_   = nullptr;
    QVector<tty_channel>  channels_;
    QVector<channel_view> views_;          // parallel to channels_
    // stream number -> indices into channels_/views_. 
    // Rebuilt once per set_channels() so the hot path is a hash lookup, not a scan
    QHash<std::uint8_t, QVector<int>> routes_;
    QSet<std::uint8_t> after_cr_;          // streams whose last character was a "\r"
};

} // namespace opentm::tm_ui
