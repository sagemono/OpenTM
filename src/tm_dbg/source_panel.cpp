#include "source_panel.h"

#include <QComboBox>
#include <QCompleter>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QTextBlock>
#include <QVBoxLayout>

#include <utility>

namespace opentm::tm_ui {

namespace {

class gutter : public QWidget {
public:
    explicit gutter(source_view* view) : QWidget(view), view_(view) { setCursor(Qt::PointingHandCursor); }
    QSize sizeHint() const override { return {view_->gutter_width(), 0}; }

protected:
    void paintEvent(QPaintEvent* e) override { view_->paint_gutter(e); }
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() != Qt::LeftButton) return;
        if (const int line = view_->line_at(e->pos().y())) emit view_->breakpoint_toggled(line);
    }
    // the first click has done it; by default this would be a second one, which undoes it
    void mouseDoubleClickEvent(QMouseEvent*) override {}

private:
    source_view* view_;
};

} // namespace

source_view::source_view(QWidget* parent) : QPlainTextEdit(parent) {
    gutter_ = new gutter(this);
    setReadOnly(true);
    setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    setLineWrapMode(QPlainTextEdit::NoWrap);
    setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    setTabStopDistance(4 * fontMetrics().horizontalAdvance(QLatin1Char(' ')));
    connect(this, &QPlainTextEdit::blockCountChanged, this, [this] { place_gutter(); });
    connect(this, &QPlainTextEdit::updateRequest, this, [this](const QRect& r, int dy) {
        if (dy != 0) gutter_->scroll(0, dy);
        else         gutter_->update(0, r.y(), gutter_->width(), r.height());
    });
    place_gutter();
}

int source_view::gutter_width() const {
    const int digits = std::max(4, static_cast<int>(QString::number(blockCount()).size()));
    return fontMetrics().height() * 2 + digits * fontMetrics().horizontalAdvance(QLatin1Char('9')) + 6;
}

void source_view::place_gutter() {
    setViewportMargins(gutter_width(), 0, 0, 0);
    const auto r = contentsRect();
    gutter_->setGeometry(r.left(), r.top(), gutter_width(), r.height());
}

void source_view::resizeEvent(QResizeEvent* e) {
    QPlainTextEdit::resizeEvent(e);
    place_gutter();
}

void source_view::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_F9) {
        emit breakpoint_toggled(textCursor().blockNumber() + 1);
        return;
    }
    QPlainTextEdit::keyPressEvent(e);
}

int source_view::line_at(int y) const {
    for (auto block = firstVisibleBlock(); block.isValid(); block = block.next()) {
        const auto r = blockBoundingGeometry(block).translated(contentOffset());
        if (y < r.top()) return 0;
        if (y < r.bottom()) return block.blockNumber() + 1;
    }
    return 0;
}

void source_view::paint_gutter(QPaintEvent* e) {
    QPainter p(gutter_);
    p.fillRect(e->rect(), palette().color(QPalette::AlternateBase));
    p.setRenderHint(QPainter::Antialiasing);
    p.setFont(font());
    const int h = fontMetrics().height();
    for (auto block = firstVisibleBlock(); block.isValid(); block = block.next()) {
        const auto r = blockBoundingGeometry(block).translated(contentOffset());
        if (r.top() > e->rect().bottom()) break;
        const int line = block.blockNumber() + 1;
        const int top  = static_cast<int>(r.top());

        if (breakpoint_lines_.contains(line)) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0xd0, 0x2a, 0x2a));
            p.drawEllipse(QRectF(2, top + 2, h - 4, h - 4));
        }
        if (line == current_line_) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0xe0, 0xa0, 0x00));
            const qreal x = h, y = top + h / 2.0, s = h / 2.0 - 2;
            p.drawPolygon(QPolygonF{{x + 2, y - s}, {x + h - 3, y}, {x + 2, y + s}});
        }
        // lines without code are pale, a breakpoint there moves down
        p.setPen(palette().color(code_lines_.contains(line) ? QPalette::Active : QPalette::Disabled, QPalette::Text));
        p.drawText(0, top, gutter_->width() - 5, h, Qt::AlignRight, QString::number(line));
    }
}

void source_view::set_marks(QSet<int> code_lines, QSet<int> breakpoint_lines) {
    code_lines_       = std::move(code_lines);
    breakpoint_lines_ = std::move(breakpoint_lines);
    gutter_->update();
}

void source_view::set_current_line(int line) {
    current_line_ = line;
    QList<QTextEdit::ExtraSelection> marks;
    const auto block = document()->findBlockByNumber(line - 1);
    if (line > 0 && block.isValid()) {
        QTextEdit::ExtraSelection s;
        s.cursor = QTextCursor(block);
        s.format.setBackground(QColor(0xe0, 0xa0, 0x00, 0x50));
        s.format.setProperty(QTextFormat::FullWidthSelection, true);
        marks << s;
    }
    setExtraSelections(marks);
    gutter_->update();
}

void source_view::go_to_line(int line) {
    const auto block = document()->findBlockByNumber(line - 1);
    if (!block.isValid()) return;
    setTextCursor(QTextCursor(block));
    // stepping through a function should not move the text at every step
    const int row    = blockBoundingGeometry(block).translated(contentOffset()).toRect().top() / fontMetrics().height();
    const int height = viewport()->height() / fontMetrics().height();
    if (row < 2 || row > height - 3) centerCursor();
}

source_panel::source_panel(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* bar = new QHBoxLayout;
    files_ = new QComboBox(this);
    files_->setEditable(true);
    files_->setInsertPolicy(QComboBox::NoInsert);
    files_->setMinimumContentsLength(30);
    files_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    files_->lineEdit()->setPlaceholderText(tr("Source file, type a part of its name"));
    files_->completer()->setFilterMode(Qt::MatchContains);
    files_->completer()->setCompletionMode(QCompleter::PopupCompletion);
    bar->addWidget(files_, 1);
    note_ = new QLabel(this);
    bar->addWidget(note_);
    find_ = new QPushButton(tr("Find File..."), this);
    find_->hide();
    bar->addWidget(find_);
    layout->addLayout(bar);
    view_ = new source_view(this);
    layout->addWidget(view_, 1);

    connect(files_, &QComboBox::activated, this, [this](int row) {
        const auto file = files_->itemData(row).toString();
        if (!file.isEmpty()) show_line(file, 1);
    });
    connect(find_, &QPushButton::clicked, this, &source_panel::find_by_hand);
    connect(view_, &source_view::breakpoint_toggled, this, [this](int line) {
        if (!shown_path_.isEmpty()) emit breakpoint_toggled(file_, line);
    });
    clear();
}

void source_panel::clear() {
    files_->clear();
    file_.clear();
    shown_path_.clear();
    current_file_.clear();
    current_line_ = 0;
    find_->hide();
    note_->clear();
    view_->set_current_line(0);
    view_->set_marks({}, {});
    view_->setPlainText(tr("Load a program that was built with -g to see its sources here."));
}

void source_panel::set_program(const QString& elf_path, const QStringList& files) {
    clear();
    const QFileInfo elf(elf_path);
    elf_dir_ = elf.absolutePath();
    built_   = elf.lastModified();

    auto sorted = files;
    std::sort(sorted.begin(), sorted.end(), [](const QString& a, const QString& b) {
        const int c = QString::compare(QFileInfo(a).fileName(), QFileInfo(b).fileName(), Qt::CaseInsensitive);
        return c != 0 ? c < 0 : a < b;
    });
    for (const auto& f : sorted) {
        const QFileInfo info(f);
        files_->addItem(QStringLiteral("%1  (%2)").arg(info.fileName(), info.path()), f);
    }
    files_->setCurrentIndex(-1);
    if (sorted.isEmpty()) view_->setPlainText(tr("This program has no line information. Build it with -g, in PSL1GHT with 'make DEBUG=1'."));
}

QString source_panel::locate(const QString& file) const {
    QStringList tries;
    for (const auto& [from, to] : moved_) {
        if (file.startsWith(from)) tries << to + file.mid(from.size());
    }
    if (QDir::isAbsolutePath(file)) {
        tries << file;
    } else {
        // the program does not say where it was compiled, mostly beside the .elf or in a folder below
        for (const char* dir : {".", "build", "source", "src"}) tries << QDir(elf_dir_).filePath(QLatin1String(dir) + QLatin1Char('/') + file);
    }
    for (const auto& t : tries) {
        if (QFileInfo(t).isFile()) return QDir::cleanPath(t);
    }
    return {};
}

bool source_panel::open(const QString& file) {
    const auto path = locate(file);
    const auto time = path.isEmpty() ? QDateTime() : QFileInfo(path).lastModified();
    if (file == file_ && path == shown_path_ && time == shown_time_) return !path.isEmpty();

    file_       = file;
    shown_path_ = path;
    shown_time_ = time;
    note_->clear();
    files_->setCurrentIndex(files_->findData(file));
    files_->setToolTip(path.isEmpty() ? file : path);

    QFile f(path);
    if (path.isEmpty() || !f.open(QIODevice::ReadOnly)) {
        shown_path_.clear();
        view_->setPlainText(tr("%1\n\nis not on this PC or cannot be read. Use Find File... if it is in another folder.").arg(file));
    } else {
        view_->setPlainText(QString::fromUtf8(f.readAll()));
        if (built_.isValid() && time > built_) set_note(tr("changed after the build, lines may be off"));
    }
    find_->setVisible(shown_path_.isEmpty());
    refresh_current();
    emit file_shown(file_);
    return !shown_path_.isEmpty();
}

void source_panel::set_note(const QString& text) {
    note_->setText(text.isEmpty() ? QString() : QStringLiteral(" %1 ").arg(text));
}

bool source_panel::show_line(const QString& file, int line) {
    if (!open(file)) return false;
    view_->go_to_line(line);
    return true;
}

void source_panel::set_current(const QString& file, int line) {
    current_file_ = file;
    current_line_ = line;
    refresh_current();
}

void source_panel::refresh_current() {
    const bool here = !shown_path_.isEmpty() && current_file_ == file_;
    view_->set_current_line(here ? current_line_ : 0);
}

void source_panel::set_marks(const QSet<int>& code_lines, const QSet<int>& breakpoint_lines) {
    if (shown_path_.isEmpty()) view_->set_marks({}, {});
    else                       view_->set_marks(code_lines, breakpoint_lines);
}

void source_panel::find_by_hand() {
    const auto name   = QFileInfo(file_).fileName();
    const auto chosen = QFileDialog::getOpenFileName(this, tr("Where is %1?").arg(name), elf_dir_, tr("%1 (%1);;All files (*)").arg(name));
    if (chosen.isEmpty()) return;

    // the folders above that have the same name moved together
    auto from = file_, to = QDir::cleanPath(chosen);
    if (QFileInfo(to).fileName() == name) {
        while (from.contains(QLatin1Char('/')) && to.contains(QLatin1Char('/')) && from.section(QLatin1Char('/'), -1) == to.section(QLatin1Char('/'), -1)) {
            from = from.section(QLatin1Char('/'), 0, -2);
            to   = to.section(QLatin1Char('/'), 0, -2);
        }
        if (from.isEmpty()) {
            from = file_;
            to   = QDir::cleanPath(chosen);
        } else if (from != file_) {
            from += QLatin1Char('/');
            to   += QLatin1Char('/');
        }
    }
    moved_.prepend({from, to});
    const auto file = file_;
    show_line(file, current_file_ == file ? current_line_ : 1);
}

} // namespace opentm::tm_ui
