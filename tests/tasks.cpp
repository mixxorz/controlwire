#include "tasks.hpp"
#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <iostream>

#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::cerr << __LINE__ << " failed: " << #x << std::endl;                                         \
            std::abort();                                                                                    \
        }                                                                                                    \
    } while (false)

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const auto now = QDateTime::fromString("2026-03-01T00:00:00Z", Qt::ISODate);
    Object weekly{{"weekday", 7}, {"time", "09:49:30"}, {"zone", "Asia/Manila"}};
    CHECK(utc(nextWeekly(weekly, now)) == "2026-03-01T01:49:30Z");
    weekly["until"] = "2026-03-01";
    CHECK(!nextWeekly(weekly, now.addDays(1)).isValid());
    Object dst{{"weekday", 7}, {"time", "02:30:00"}, {"zone", "America/New_York"}};
    CHECK(utc(nextWeekly(dst, now.addDays(6))) == "2026-03-15T06:30:00Z");
    dst["time"] = "01:30:00";
    auto before = QDateTime::fromString("2026-11-01T00:00:00Z", Qt::ISODate);
    CHECK(utc(nextWeekly(dst, before)) == "2026-11-01T05:30:00Z");
    CHECK(utc(nextWeekly(dst, before.addSecs(6 * 3600))) == "2026-11-08T06:30:00Z");
    QTemporaryDir temp;
    auto path = temp.filePath("tasks.json");
    QStringList supported = {"SetInputMute", "GetStreamStatus", "GetVersion", "GetStreamServiceSettings"};
    QStringList calls;
    Object crash;
    auto call = [&](QString name, Object data) {
        calls << name;
        if (name == "SetInputMute") {
            CHECK(data["inputName"] == "Desk");
            CHECK(data["inputMuted"] == false);
            QFile f(path);
            CHECK(f.open(QIODevice::ReadOnly));
            crash = QJsonDocument::fromJson(f.readAll()).object();
        }
        bool ok = name != "GetVersion";
        return Object{{"requestStatus", Object{{"code", ok ? 100 : 500}, {"result", ok}}}};
    };
    Object unmute{{"requestType", "SetInputMute"},
                  {"requestData", Object{{"inputName", "Desk"}, {"inputMuted", false}}}};
    Object spec{{"schedule", Object{{"at", utc(now.addSecs(10))}}},
                {"steps", Array{unmute, Object{{"requestType", "GetVersion"}},
                                Object{{"requestType", "GetStreamStatus"}}}}};
    auto msg = [](QString op, QString id, Object data = Object{}, QString role = "automation") {
        return Object{{"op", op}, {"role", role}, {"id", id}, {"data", data}};
    };
    auto create = msg("create", "desk", spec);
    {
        Tasks tasks(path, supported, call);
        CHECK(tasks.armed());
        Tasks second(path, supported, call);
        CHECK(!second.healthy());
        CHECK(tasks.handle(create, now).status == 200);
        CHECK(tasks.handle(create, now).status == 200);
        auto bad = spec;
        bad["steps"] = Array{Object{{"requestType", "GetStreamServiceSettings"}}};
        CHECK(tasks.handle(msg("create", "secret", bad), now).status == 403);
        CHECK(tasks.handle(msg("create", "secret", bad, "operator"), now).status == 200);
        CHECK(tasks.handle(msg("run", "secret"), now).status == 403);
        CHECK(tasks.handle(msg("tasks", ""), now).body["tasks"].toObject().size() == 1);
        CHECK(tasks.handle(msg("delete", "secret", {}, "operator"), now).status == 200);
        CHECK(tasks.handle(msg("create", "secret", bad, "operator"), now).status == 409);
        bad["steps"] = spec["steps"];
        bad["deadlineSeconds"] = 301;
        CHECK(tasks.handle(msg("create", "bad", bad), now).status == 400);
        CHECK(tasks.handle(msg("disable", "desk"), now).status == 200);
        CHECK(!tasks.handle(create, now).body["enabled"].toBool());
        CHECK(tasks.handle(msg("enable", "desk"), now).status == 200);
    }
    {
        Tasks tasks(path, supported, call);
        tasks.tick(now.addSecs(9));
        CHECK(calls.isEmpty());
        tasks.tick(now.addSecs(10));
        tasks.tick(now.addSecs(11));
        CHECK(calls == QStringList({"SetInputMute", "GetVersion"}));
        auto item = tasks.handle(create, now.addSecs(11)).body;
        CHECK(!item["enabled"].toBool());
        CHECK(item["history"].toArray().first().toObject()["result"] == "failure");
        CHECK(tasks.handle(msg("create", "other", spec), now.addSecs(15)).status == 409);
    }
    CHECK(saveJson(path, crash));
    {
        Tasks tasks(path, supported, call);
        tasks.tick(now.addSecs(11));
        CHECK(calls.size() == 2);
        CHECK(tasks.handle(msg("get", "desk"), now).body["history"].toArray().first().toObject()["result"] ==
              "unknown");
        CHECK(tasks.handle(msg("create", "safety", spec), now).status == 200);
        CHECK(tasks.arm(false));
    }
    {
        Tasks tasks(path, supported, call);
        CHECK(!tasks.armed());
        CHECK(tasks.handle(msg("run", "safety"), now).status == 409);
        tasks.tick(now.addSecs(10));
        CHECK(tasks.arm(true));
        tasks.tick(now.addSecs(11));
        CHECK(calls.size() == 2);
        CHECK(
            tasks.handle(msg("get", "safety"), now).body["history"].toArray().first().toObject()["result"] ==
            "missed");
        CHECK(tasks.handle(msg("create", "late", spec), now).status == 200);
        tasks.tick(now.addSecs(26));
        CHECK(calls.size() == 2);
        Object edited{{"schedule", weekly},
                      {"steps", Array{Object{{"requestType", "GetStreamStatus"}}}},
                      {"enabled", true}};
        CHECK(tasks.handle(msg("edit", "late", edited), now).status == 200);
        CHECK(tasks.handle(msg("run", "late"), now).status == 200);
        tasks.tick(now.addSecs(6570));
        CHECK(calls.size() == 4);
        CHECK(!tasks.handle(msg("get", "late"), now).body["enabled"].toBool());
    }
    CHECK(saveJson(path, {}));
    Tasks invalid(path, supported, call);
    CHECK(!invalid.healthy());
    CHECK(invalid.handle(create, now).status == 503);
    std::cout << "Scheduler checks passed\n";
}
