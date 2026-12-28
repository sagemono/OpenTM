#pragma once

#include <QList>
#include <QString>
#include <QWidget>

#include <cstdint>

class QComboBox;
class QPlainTextEdit;

namespace opentm::tm_ui {

// What the program prints. One view with a choice of streams, as the names do not tell for sure
// which one a program uses: on a DEX console both stdout and stderr of a PSL1GHT program came as PPU.
class tty_panel : public QWidget {
    Q_OBJECT
public:
    explicit tty_panel(QWidget* parent = nullptr);

    QPlainTextEdit* view() const { return view_; }

public slots:
    void append(std::uint8_t stream, const QString& text);
    void clear();

private:
    struct piece {
        std::uint8_t stream;
        QString      text;
    };
    bool shows(std::uint8_t stream) const;
    void show_text(const QString& text);
    void show_again();

    QComboBox*      streams_ = nullptr;
    QPlainTextEdit* view_    = nullptr;
    QList<piece>    pieces_;        // of all streams, for when the choice changes
    qsizetype       length_ = 0;
};

} // namespace opentm::tm_ui
