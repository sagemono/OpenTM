#include <catch2/catch_test_macros.hpp>

#include <tm_dbg/debugger_panel.h>
#include <tm_dbg/debugger_window.h>
#include <tm_session/session_api.h>

#include <QApplication>
#include <QSettings>
#include <QStandardPaths>
#include <QTreeWidget>

using namespace opentm::tm_ui;
using opentm::tm_core::dbgp::ppu_thread_info;

namespace {

void ensure_app() {
    if (QCoreApplication::instance()) return;
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QStandardPaths::setTestModeEnabled(true);
    static int   argc = 1;
    static char  name[] = "tm_dbg_tests";
    static char* argv[] = {name, nullptr};
    new QApplication(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("opentm-tests"));
    QCoreApplication::setApplicationName(QStringLiteral("tm_dbg_tests"));
}

ppu_thread_info thread(std::uint64_t id, std::uint32_t state) {
    ppu_thread_info t;
    t.thread_id = id;
    t.state     = state;
    return t;
}

} // namespace

TEST_CASE("threads of another process are not taken over", "[debugger_window]") {
    ensure_app();
    session_backend in_process;
    target_record r;
    r.host = QStringLiteral("127.0.0.1");   // nothing is connected, the events do not get to run
    r.port = 9;
    r.type = opentm::tm_core::target_type::cfw_dex;
    debugger_window w(in_process, r);
    auto* session = w.findChild<session_api*>();
    auto* panel   = w.findChild<debugger_panel*>();
    REQUIRE(session);
    REQUIRE(panel);

    QList<quint64> halted;
    QObject::connect(panel, &debugger_panel::halt_requested, [&](const QList<quint64>& ids) { halted = ids; });

    session_api::process_summary p;
    p.pid = 0x1000500;
    emit session->process_list_ready({p});

    // the kernel explorer of the target manager looks at another one
    emit session->threads_ready(0x1000300, {thread(0x99, 1), thread(0x9a, 1)});
    CHECK(halted.isEmpty());

    emit session->threads_ready(0x1000500, {thread(0x80, 1)});
    CHECK(halted == QList<quint64>{0x80});

    emit session->threads_ready(0x1000300, {thread(0x99, 6)});
    QStringList shown;
    for (auto* tree : w.findChildren<QTreeWidget*>()) {
        for (int i = 0; i < tree->topLevelItemCount(); ++i) shown << tree->topLevelItem(i)->text(0);
    }
    INFO(shown.join(QLatin1Char(' ')).toStdString());
    CHECK(shown.filter(QStringLiteral("80")).size() >= 1);
    CHECK(shown.filter(QStringLiteral("99")).isEmpty());
}
