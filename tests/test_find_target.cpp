#include <tm_session/find_target.h>

#include <catch2/catch_test_macros.hpp>

using namespace opentm::tm_ui;
using opentm::tm_core::target_type;

namespace {

target_record stored(const char* id, const char* name, const char* host, quint16 port, target_type type) {
    target_record r;
    r.id = QString::fromLatin1(id); r.name = QString::fromLatin1(name); r.host = QString::fromLatin1(host);
    r.port = port; r.type = type;
    return r;
}

bool nobody(const QString&) { return false; }

} // namespace

TEST_CASE("a target is found by its name", "[find_target]") {
    const QList<target_record> all{stored("a", "PS3Dev", "10.0.0.5", 1000, target_type::cfw_dex),
                                   stored("b", "Tool", "10.0.0.6", 8530, target_type::decr_tcp),
                                   stored("c", "tool", "10.0.0.7", 1000, target_type::cfw_dex),
                                   stored("d", "Two Words", "10.0.0.8", 1000, target_type::cfw_dex)};
    const auto id = [&](const target_query& q) { const auto c = find_target(all, q, nobody); return c.target ? c.target->id : QStringLiteral("-"); };
    CHECK(id({"ps3dev"}) == "a");
    CHECK(id({"two words"}) == "d");
    CHECK(id({"Tool"}) == "b");
    CHECK(id({"tool"}) == "c");
    CHECK(id({"TOOL", 0, target_type::decr_tcp}) == "b");
    CHECK(id({"TOOL", 1000}) == "c");

    const auto several = find_target(all, {"TOOL"}, nobody);
    CHECK_FALSE(several.target);
    CHECK(several.error.contains("10.0.0.6:8530"));
    CHECK(several.error.contains("10.0.0.7:1000"));
    CHECK_FALSE(several.error.contains("PS3Dev"));

    const auto other_port = find_target(all, {"PS3Dev", 8530}, nobody);
    CHECK_FALSE(other_port.target);
    CHECK(other_port.error.contains("10.0.0.5:1000"));
}

TEST_CASE("an address finds the stored target, or is used as it is", "[find_target]") {
    const QList<target_record> all{stored("a", "PS3Dev", "10.0.0.5", 1000, target_type::cfw_dex),
                                   stored("b", "one", "kit.lan", 8530, target_type::decr_tcp),
                                   stored("c", "two", "kit.lan", 1000, target_type::cfw_dex),
                                   stored("d", "twice", "10.0.0.5", 1000, target_type::cfw_dex)};
    const auto found = [&](const target_query& q) { return find_target(all, q, nobody); };
    REQUIRE(found({"10.0.0.5"}).target);
    CHECK(found({"10.0.0.5"}).target->id == "a");
    CHECK(found({"10.0.0.5:1000"}).target->name == "PS3Dev");
    CHECK_FALSE(found({"KIT.lan"}).target);
    CHECK(found({"KIT.lan:1000"}).target->id == "c");
    CHECK(found({"kit.lan", 0, target_type::decr_tcp}).target->id == "b");

    const auto other = found({"10.0.0.5:8530"});   // stored with another port
    REQUIRE(other.target);
    CHECK(other.target->type == target_type::decr_tcp);
    CHECK(other.target->id == "10.0.0.5:8530");
    CHECK(found({"10.0.0.9"}).target->port == 8530);
    CHECK(found({"10.0.0.9:1000"}).target->type == target_type::cfw_dex);
    CHECK(found({"10.0.0.9", 0, target_type::cfw_dex}).target->port == 1000);
    CHECK(found({"10.0.0.9:2000", 3000}).target->port == 3000);
    CHECK(found({"::1"}).target->host == "::1");
}

TEST_CASE("a word that is no target is not taken for an address", "[find_target]") {
    const QList<target_record> all{stored("a", "PS3Dev", "10.0.0.5", 1000, target_type::cfw_dex)};
    const auto typo = find_target(all, {"PS3Dve"}, nobody);
    CHECK_FALSE(typo.target);
    CHECK(typo.error.contains("PS3Dev  10.0.0.5:1000  DEX"));
    CHECK(find_target({}, {"PS3Dve"}, nobody).error.contains("none is stored"));
    CHECK_FALSE(find_target(all, {""}, nobody).target);
    CHECK_FALSE(find_target(all, {"a b"}, nobody).target);
    CHECK_FALSE(find_target(all, {"kit:0"}, nobody).target);

    QString asked;
    const auto host = find_target(all, {"kit"}, [&](const QString& h) { asked = h; return true; });
    REQUIRE(host.target);
    CHECK(asked == "kit");
    CHECK(host.target->host == "kit");
    CHECK(find_target(all, {"kit:1000"}, nobody).target);   // clearly an address
}

TEST_CASE("an open connection to the wanted console is found", "[find_target]") {
    const QList<target_record> all{stored("a", "PS3Dev", "kit.lan", 1000, target_type::cfw_dex)};
    const QList<target_record> open{stored("x", "X", "10.0.0.5", 1000, target_type::cfw_dex), stored("y", "Y", "10.0.0.6", 8530, target_type::decr_tcp)};
    const auto same = [](const QString& a, const QString& b) { return a == "10.0.0.5" && b == "kit.lan"; };
    const auto id = [&](const target_query& q, const QList<target_record>& there) {
        const auto r = find_open_target(there, find_target(all, q, nobody), same);
        return r ? r->id : QStringLiteral("-");
    };
    CHECK(id({"PS3Dev"}, open) == "x");
    CHECK(id({"10.0.0.5"}, open) == "x");                              // would be a DECR on 8530 otherwise
    CHECK(id({"10.0.0.5:1000"}, open) == "x");
    CHECK(id({"10.0.0.5:8530"}, open) == "-");                         // said so
    CHECK(id({"10.0.0.5", 0, target_type::decr_tcp}, open) == "-");
    CHECK(id({"10.0.0.7"}, open) == "-");
    CHECK(id({"PS3Dve"}, open) == "-");
    CHECK(id({"10.0.0.5"}, open + QList<target_record>{stored("z", "Z", "10.0.0.5", 2000, target_type::cfw_dex)}) == "-");   // which one?
}
