#pragma once

#include <QDateTime>
#include <QHash>
#include <QPlainTextEdit>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <utility>

class QComboBox;
class QLabel;
class QPushButton;

namespace opentm::tm_ui {

// Text with line numbers and marks at the left. A click there asks for a breakpoint.
class source_view : public QPlainTextEdit {
    Q_OBJECT
public:
    explicit source_view(QWidget* parent = nullptr);

    void set_marks(QSet<int> code_lines, QSet<int> breakpoint_lines);
    void set_current_line(int line);   // 0 = none
    int  current_line() const { return current_line_; }
    void go_to_line(int line);

    int  gutter_width() const;
    void paint_gutter(QPaintEvent* e);
    int  line_at(int y) const;   // 0 = below the text

signals:
    void breakpoint_toggled(int line);

protected:
    void resizeEvent(QResizeEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;

private:
    void place_gutter();

    QWidget*  gutter_ = nullptr;
    QSet<int> code_lines_;
    QSet<int> breakpoint_lines_;
    int       current_line_ = 0;
};

// Shows one source file of the program at a time. It knows files and lines only,
// what they mean in the program is up to debugger_panel.
class source_panel : public QWidget {
    Q_OBJECT
public:
    explicit source_panel(QWidget* parent = nullptr);

    void set_program(const QString& elf_path, const QStringList& files);
    void clear();

    bool has(const QString& file) const { return !locate(file).isEmpty(); }
    // false if the file is not on this PC
    bool show_line(const QString& file, int line);
    // where the program stands, which may be in no file at all
    void set_current(const QString& file, int line);
    void set_marks(const QSet<int>& code_lines, const QSet<int>& breakpoint_lines);

    QString      file() const { return file_; }
    source_view* view() const { return view_; }

signals:
    void file_shown(const QString& file);
    void breakpoint_toggled(const QString& file, int line);

private:
    bool    open(const QString& file);
    QString locate(const QString& file) const;
    void    find_by_hand();
    void    refresh_current();
    void    set_note(const QString& text);

    QComboBox*   files_ = nullptr;
    QLabel*      note_  = nullptr;
    QPushButton* find_  = nullptr;
    source_view* view_  = nullptr;

    QString   elf_dir_;
    QDateTime built_;
    QString   file_;           // as the program calls it
    QString   shown_path_;     // where it really is, empty if it was not found
    QDateTime shown_time_;
    QString   current_file_;
    int       current_line_ = 0;
    QList<std::pair<QString, QString>> moved_;   // folder in the program, folder here
};

} // namespace opentm::tm_ui
