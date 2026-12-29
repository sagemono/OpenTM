#include <tm_session/stored_targets.h>

#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QSettings>
#include <QTemporaryDir>

using namespace opentm::tm_ui;
using opentm::tm_core::target_type;

TEST_CASE("targets stored by 0.0.3 are read", "[stored_targets]") {
    const QTemporaryDir dir;
    const auto path = dir.filePath(QStringLiteral("OpenTM.conf"));
    QFile f(path);
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write("[targets]\n"
            "1\\file_server_dir=/srv/app\n1\\home_dir=/dev_hdd0/game\n1\\host=10.0.0.5\n1\\id=a-b-c\n1\\lo_ppu_dis=true\n"
            "1\\mac=00:11:22:33:44:55\n1\\name=PS3Dev\n1\\port=1000\n1\\rs_kind=3\n1\\rs_mode=1\n1\\to_reconnect=5000\n1\\type=PS3_DBG_DEX\n"
            "2\\host=10.0.0.6\n2\\name=old\n2\\port=8530\n2\\type=PS3_DEH_TCP\n"
            "size=2\n");
    f.close();

    QSettings s(path, QSettings::IniFormat);
    bool without_id = false;
    const auto all = read_targets(s, &without_id);
    REQUIRE(all.size() == 2);
    CHECK(all[0].id == "a-b-c");
    CHECK(all[0].name == "PS3Dev");
    CHECK(all[0].host == "10.0.0.5");
    CHECK(all[0].port == 1000);
    CHECK(all[0].type == target_type::cfw_dex);
    CHECK(all[0].mac == "00:11:22:33:44:55");
    CHECK(all[0].file_server_dir == "/srv/app");
    CHECK(all[0].home_dir == "/dev_hdd0/game");
    CHECK(all[0].load.disable_ppu_debug);
    CHECK(all[0].reset_kind == target_record::reset_quick_hard);
    CHECK(all[0].reset_mode == target_record::reset_ssm_mode);
    CHECK(all[0].timeouts.reconnect_ms == 5000);
    CHECK(all[1].type == target_type::decr_tcp);
    CHECK(without_id);
    CHECK_FALSE(all[1].id.isEmpty());
}

TEST_CASE("stored targets are the same after writing and reading", "[stored_targets]") {
    const QTemporaryDir dir;
    QSettings s(dir.filePath(QStringLiteral("OpenTM.conf")), QSettings::IniFormat);
    target_record a;
    a.id = QStringLiteral("a"); a.name = QStringLiteral("one, \"two\" & three"); a.host = QStringLiteral("10.0.0.5"); a.port = 1000; a.type = target_type::cfw_dex;
    a.load.paramsfo_path = QStringLiteral("/x y");
    target_record b;
    b.id = QStringLiteral("b"); b.host = QStringLiteral("10.0.0.6");
    write_targets(s, {a, b});
    s.sync();
    bool without_id = false;
    auto read = read_targets(s, &without_id);
    REQUIRE(read.size() == 2);
    CHECK(to_variant(read[0]) == to_variant(a));
    CHECK(to_variant(read[1]) == to_variant(b));
    CHECK_FALSE(without_id);

    write_targets(s, {b});
    CHECK(read_targets(s).size() == 1);
    write_targets(s, {});
    CHECK(read_targets(s).isEmpty());
}
