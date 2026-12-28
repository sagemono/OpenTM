#include "qt_app.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <tm_ui/app_prefs.h>
#include <tm_ui/panels/console_panel.h>

#include <QFontDatabase>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QTabWidget>
#include <QTextBlock>

using namespace opentm::tm_ui;

namespace {

struct console {
    console() {
        panel.resize(500, 300);
        panel.show();
        spin();
        tabs = panel.findChild<QTabWidget*>();
    }

    static void spin() {
        for (int i = 0; i < 5; ++i) QCoreApplication::processEvents();
    }

    QStringList names() const {
        QStringList out;
        for (int i = 0; i < tabs->count(); ++i) out << tabs->tabText(i);
        return out;
    }

    QPlainTextEdit* view(const char* name) const {
        for (int i = 0; i < tabs->count(); ++i) {
            if (tabs->tabText(i) == QLatin1String(name)) return qobject_cast<QPlainTextEdit*>(tabs->widget(i));
        }
        return nullptr;
    }

    void lines(int from, int to) {
        for (int i = from; i < to; ++i) panel.append_stream(0x03, QStringLiteral("line %1\n").arg(i));
        spin();
    }

    const bool    app = (ensure_app(), true);   // before the first widget
    console_panel panel;
    QTabWidget*   tabs = nullptr;
};

QStringList menu_of(QPlainTextEdit* view) {
    emit view->customContextMenuRequested({1, 1});
    QStringList out;
    if (auto* menu = view->findChild<QMenu*>()) {
        for (auto* a : menu->actions()) out << a->text().remove(QLatin1Char('&'));
        delete menu;
    }
    return out;
}

} // namespace

TEST_CASE("a stream gets its own tab as soon as something arrives", "[console_panel]") {
    console c;
    CHECK(c.names() == QStringList{"All", "Program", "TM", "PPU"});
    CHECK(c.panel.current_channel_name() == "All");

    c.panel.append_stream(0x04, QStringLiteral("err\n"));
    c.panel.append_stream(0x01, QStringLiteral("kernel\n"));
    c.panel.append_stream(0x03, QStringLiteral("out\r\n"));
    c.panel.append_stream(0x05, QString(QChar(0)));   // nothing to show
    CHECK(c.names() == QStringList{"All", "Program", "TM", "KERNEL", "PPU", "PPU (STDERR)", "SPU"});
    CHECK(c.panel.current_channel_name() == "All");   // it does not come to the front

    CHECK(c.view("All")->toPlainText() == "err\nkernel\nout\n");
    CHECK(c.view("Program")->toPlainText() == "err\nout\n");
    CHECK(c.view("SPU")->toPlainText() == "err\n");
    CHECK(c.view("PPU (STDERR)")->toPlainText() == "out\n");

    c.panel.findChild<QPushButton*>()->click();
    CHECK(c.view("All")->toPlainText().isEmpty());
    CHECK(c.view("SPU")->toPlainText().isEmpty());
}

TEST_CASE("a tab can be asked for before something arrives", "[console_panel]") {
    console c;
    QStringList changed;
    QObject::connect(&c.panel, &console_panel::channel_changed, [&](const QString& n) { changed << n; });
    CHECK(c.panel.show_channel(QStringLiteral("USER 1")));
    CHECK(c.panel.current_channel_name() == "USER 1");
    CHECK(changed == QStringList{"USER 1"});
    CHECK_FALSE(c.panel.show_channel(QStringLiteral("nothing like that")));
    CHECK(c.panel.current_channel_name() == "USER 1");
}

TEST_CASE("the console stays at the end until somebody scrolls up", "[console_panel]") {
    console c;
    c.lines(0, 200);
    auto* view = c.view("All");
    auto* bar  = view->verticalScrollBar();
    REQUIRE(bar->maximum() > 50);
    CHECK(bar->value() == bar->maximum());

    bar->setValue(20);
    c.lines(200, 300);
    CHECK(bar->value() == 20);

    bar->setValue(bar->maximum());
    c.lines(300, 320);
    CHECK(bar->value() == bar->maximum());

    // filled in the background, at the end when it comes to the front
    CHECK(c.panel.show_channel(QStringLiteral("Program")));
    console::spin();
    auto* other = c.view("Program")->verticalScrollBar();
    REQUIRE(other->maximum() > 50);
    CHECK(other->value() == other->maximum());

    // scrolled up in one tab only
    other->setValue(10);
    c.lines(320, 340);
    CHECK(other->value() == 10);
    c.panel.show_channel(QStringLiteral("All"));
    console::spin();
    CHECK(bar->value() == bar->maximum());

    c.panel.clear();
    c.lines(0, 200);
    CHECK(bar->value() == bar->maximum());
}

TEST_CASE("a full tab stays at the text somebody scrolled up to", "[console_panel]") {
    ensure_app();
    const bool wrapped = GENERATE(false, true);
    CAPTURE(wrapped);
    const QString tail = wrapped ? QString(400, QLatin1Char('x')) : QString();

    console c;
    tty_channel ch;
    ch.name      = QStringLiteral("small");
    ch.streams   = {0x03};
    ch.buffer_kb = 1;   // the least there is: 1000 lines
    c.panel.set_channels({ch});
    console::spin();
    auto* view = c.view("small");
    auto* bar  = view->verticalScrollBar();
    const auto add = [&](int from, int to) {
        for (int i = from; i < to; ++i) c.panel.append_stream(0x03, QStringLiteral("line %1 %2\n").arg(i).arg(tail));
        console::spin();
    };
    const auto top = [&] { return view->cursorForPosition({1, 1}).block().text().section(QLatin1Char(' '), 0, 1); };

    add(0, 1200);
    REQUIRE(view->blockCount() == view->maximumBlockCount());
    CHECK(bar->value() == bar->maximum());

    // In the middle of a wrapped line, not only at the start of one. A line only counts as several once it was shown,
    // so show some of those that get dropped, too.
    for (int at = 0; at < 60; at += 5) {
        bar->setValue(at);
        console::spin();
    }
    const auto from = view->document()->find(QStringLiteral("line 700 ")).block();
    bar->setValue(from.firstLineNumber());
    console::spin();
    if (wrapped) {
        REQUIRE(from.lineCount() > 3);
        REQUIRE(from.firstLineNumber() > from.blockNumber());
    }
    bar->setValue(from.firstLineNumber() + (wrapped ? 2 : 0));
    console::spin();
    REQUIRE(top() == "line 700");
    const int into = bar->value() - from.firstLineNumber();

    add(1200, 1500);
    CHECK(top() == "line 700");
    CHECK(bar->value() - view->document()->find(QStringLiteral("line 700 ")).block().firstLineNumber() == into);

    // several lines in one piece
    QString piece;
    for (int i = 1500; i < 1600; ++i) piece += QStringLiteral("line %1 %2\n").arg(i).arg(tail);
    c.panel.append_stream(0x03, piece);
    console::spin();
    CHECK(top() == "line 700");

    // gone: at the oldest one that is left
    add(1600, 2000);
    CHECK(bar->value() == 0);
    CHECK(top() == "line 1001");

    bar->setValue(bar->maximum());
    add(2000, 2050);
    CHECK(bar->value() == bar->maximum());
}

TEST_CASE("each kind of line end is one line", "[console_panel]") {
    console c;
    const auto text = [&] { return c.view("All")->toPlainText(); };

    c.panel.append_stream(0x03, QStringLiteral("10%\r20%\r30%\r\nend\n"));
    CHECK(text() == "10%\n20%\n30%\nend\n");

    // in two pieces, with another stream in between
    c.panel.clear();
    c.panel.append_stream(0x03, QStringLiteral("one\r"));
    c.panel.append_stream(0x04, QStringLiteral("\nerr\n"));
    c.panel.append_stream(0x03, QStringLiteral("\n"));
    c.panel.append_stream(0x03, QStringLiteral("two\n\nthree\n"));
    CHECK(text() == "one\n\nerr\ntwo\n\nthree\n");
}

TEST_CASE("new output leaves a selection alone", "[console_panel]") {
    console c;
    c.lines(0, 100);
    auto* view = c.view("All");
    auto* bar  = view->verticalScrollBar();

    auto some = view->document()->find(QStringLiteral("line 42"));
    view->setTextCursor(some);
    const int at = bar->value();
    c.lines(100, 110);
    CHECK(view->textCursor().selectedText() == "line 42");
    CHECK(bar->value() == at);

    // up to the end: the new text does not become part of it
    view->selectAll();
    const auto all = view->textCursor().selectedText();
    c.lines(110, 120);
    CHECK(view->textCursor().selectedText() == all);
    CHECK(view->toPlainText().endsWith(QStringLiteral("line 119\n")));
}

TEST_CASE("the menu only offers what the program can do", "[console_panel]") {
    console c;
    auto plain = menu_of(c.view("All"));
    CHECK(plain.contains("Find..."));
    CHECK_FALSE(plain.contains("Save Channel to File..."));
    CHECK_FALSE(plain.contains("Console Settings..."));

    QObject::connect(&c.panel, &console_panel::save_requested, [] {});
    auto debugger = menu_of(c.view("All"));
    CHECK(debugger.contains("Save Channel to File..."));
    CHECK_FALSE(debugger.contains("Console Settings..."));
}

TEST_CASE("the console uses the font of the system if the chosen one is not installed", "[console_panel]") {
    ensure_app();
    const auto family = console_font_family();
    const int  size   = console_font_point_size();
    set_console_font(QStringLiteral("no font has this name"), 13);
    {
        // not whether it is fixed-width: without a display there may be no such font at all, as on Windows
        console c;
        const auto font = c.view("All")->font();
        CHECK(font.family() == QFontDatabase::systemFont(QFontDatabase::FixedFont).family());
        CHECK(font.pointSize() == 13);
    }
    set_console_font(family, size);
}
