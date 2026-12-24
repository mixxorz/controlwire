#include "tasks.hpp"
#include <QFile>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScopedValueRollback>
#include <QTimeZone>

bool saveJson(const QString &path, const Object &value) {
    QSaveFile file(path);
    auto data = QJsonDocument(value).toJson(QJsonDocument::Compact);
    return file.open(QIODevice::WriteOnly) &&
           file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) &&
           file.write(data) == data.size() && file.commit();
}
QString utc(QDateTime time) { return time.toUTC().toString(Qt::ISODate); }
static QDateTime parse(QString value) {
    auto t = QDateTime::fromString(value, Qt::ISODate);
    return t.isValid() && utc(t) == value ? t : QDateTime();
}

QDateTime nextWeekly(Object schedule, QDateTime after) {
    QTimeZone zone(schedule["zone"].toString().toUtf8());
    auto time = QTime::fromString(schedule["time"].toString(), "HH:mm:ss");
    auto end = QDate::fromString(schedule["until"].toString(), Qt::ISODate);
    auto day = schedule["weekday"].toInt();
    if (!zone.isValid() || !time.isValid() || day < 1 || day > 7)
        return {};
    auto date = after.toTimeZone(zone).date();
    date = date.addDays((day + 7 - date.dayOfWeek()) % 7);
    for (int i = 0; i < 3; ++i, date = date.addDays(7)) {
        if (end.isValid() && end < date)
            break;
        // Test offsets on both sides of a transition. No match means a gap.
        auto wall = QDateTime(date, time, QTimeZone::utc());
        QDateTime first;
        for (int delta : {-36, 0, 36}) {
            auto candidate = wall.addSecs(-zone.offsetFromUtc(wall.addSecs(delta * 3600)));
            auto local = candidate.toTimeZone(zone);
            if (local.date() == date && local.time() == time && (!first.isValid() || candidate < first))
                first = candidate;
        }
        if (first.isValid() && first > after)
            return first;
    }
    return {};
}

bool routine(const QString &type) {
    static const QStringList names = {"GetVersion",
                                      "GetStats",
                                      "GetStreamStatus",
                                      "StartStream",
                                      "StopStream",
                                      "GetSceneList",
                                      "GetCurrentProgramScene",
                                      "SetCurrentProgramScene",
                                      "GetInputList",
                                      "GetInputMute",
                                      "SetInputMute"};
    return names.contains(type);
}

Reply error(int status, QString reason, QString outcome) {
    return {status, {{"error", reason}, {"outcome", outcome}}};
}
static Reply storage() { return error(503, "state_unavailable"); }
static bool only(Object obj, QStringList keys) {
    for (auto key : obj.keys())
        if (!keys.contains(key))
            return false;
    return true;
}
QString Tasks::validate(Object spec, bool automation) const {
    const auto schedule = spec["schedule"].toObject();
    auto steps = spec["steps"].toArray();
    auto deadline = spec.value("deadlineSeconds").toInt(-1);
    if (!only(spec, {"schedule", "steps", "deadlineSeconds", "enabled"}) ||
        (spec.contains("enabled") && !spec["enabled"].isBool()) ||
        (spec.contains("deadlineSeconds") && (deadline < 1 || deadline > 300)) || steps.isEmpty() ||
        steps.size() > 12 || QJsonDocument(spec).toJson(QJsonDocument::Compact).size() > 4096)
        return "invalid_task";
    if (schedule.contains("at")) {
        if (schedule.size() != 1 || !parse(schedule["at"].toString()).isValid())
            return "invalid_utc";
    } else {
        auto end = schedule["until"].toString();
        auto time = schedule["time"].toString();
        if (!only(schedule, {"weekday", "time", "zone", "until"}) || schedule["weekday"].toInt() < 1 ||
            schedule["weekday"].toInt() > 7 ||
            !QTimeZone::isTimeZoneIdAvailable(schedule["zone"].toString().toUtf8()) || time.isEmpty() ||
            QTime::fromString(time, "HH:mm:ss").toString("HH:mm:ss") != time ||
            (schedule.contains("until") &&
             (end.isEmpty() || QDate::fromString(end, Qt::ISODate).toString(Qt::ISODate) != end)))
            return "invalid_weekly";
    }
    for (auto s : steps) {
        auto step = s.toObject();
        auto type = step["requestType"].toString();
        if (!only(step, {"requestType", "requestData"}) || type.isEmpty() ||
            (step.contains("requestData") && !step["requestData"].isObject()))
            return "invalid_step";
        if (automation && !routine(type))
            return "forbidden";
        if (!supported.contains(type))
            return "unsupported";
    }
    return {};
}

Tasks::Tasks(QString path, QStringList supported, Call call)
    : path(path), lock(path + ".lock"), supported(supported), call(call) {
    lock.setStaleLockTime(0);
    if (!lock.tryLock())
        return;
    QFile file(path);
    if (!file.exists()) {
        commit({{"version", 1}, {"tasks", Object{}}, {"deleted", Object{}}, {"armed", true}});
        return;
    }
    if (!file.open(QIODevice::ReadOnly) || file.size() > 2 * 1024 * 1024)
        return;
    state = QJsonDocument::fromJson(file.readAll()).object();
    if (state["version"] != 1 || !state["armed"].isBool() || !state["tasks"].isObject() ||
        !state["deleted"].isObject())
        return;
    for (auto value : entries()) {
        auto task = value.toObject();
        auto role = task["role"].toString();
        auto spec = task["spec"].toObject();
        if ((role != "automation" && role != "operator") || !task["enabled"].isBool() ||
            !task["history"].isArray() || !validate(spec, role == "automation").isEmpty() ||
            (task["enabled"].toBool() && !parse(task["next"].toString()).isValid()))
            return;
    }
    valid = true;
}

bool Tasks::commit(Object changed) {
    valid = saveJson(path, changed);
    if (valid)
        state = changed;
    return valid;
}
bool Tasks::arm(bool value) {
    if (!valid)
        return false;
    // A local rearm must never rescue an already-due cue from a disarmed interval.
    if (value && !armed()) {
        if (running)
            return false;
        auto now = QDateTime::currentDateTimeUtc();
        for (auto id : entries().keys()) {
            auto task = entries()[id].toObject();
            if (task["enabled"].toBool() && parse(task["next"].toString()) <= now &&
                execute(id, now, false).status != 200)
                return false;
        }
    }
    auto changed = state;
    changed["armed"] = value;
    return commit(changed);
}
bool Tasks::put(QString id, Object task) {
    auto changed = state;
    auto tasks = entries();
    tasks[id] = task;
    changed["tasks"] = tasks;
    return commit(changed);
}

static void advance(Object &task, QDateTime now, bool initial) {
    auto schedule = task["spec"].toObject()["schedule"].toObject();
    auto next = schedule.contains("at") ? (initial ? parse(schedule["at"].toString()) : QDateTime())
                                        : nextWeekly(schedule, now);
    task["next"] = utc(next);
    if (!next.isValid())
        task["enabled"] = false;
}

Reply Tasks::handle(Object m, QDateTime now) {
    auto op = m["op"].toString(), id = m["id"].toString(), role = m["role"].toString();
    auto data = m["data"].toObject();
    bool automation = role == "automation";
    if (!automation && role != "operator")
        return error(403, "role");
    if (op == "status") {
        Array requests;
        for (auto type : supported)
            if (!automation || routine(type))
                requests.append(type);
        return {200,
                {{"online", true},
                 {"armed", armed()},
                 {"stateHealthy", valid},
                 {"availableRequests", requests},
                 {"utc", utc(now)}}};
    }
    if (running)
        return error(429, "busy");
    if (op == "obs") {
        auto type = m["requestType"].toString();
        if (automation && !routine(type))
            return error(403, "forbidden");
        if (!supported.contains(type))
            return error(400, "unsupported");
        if (!armed() && !(routine(type) && type.startsWith("Get")))
            return error(409, "disarmed");
        QScopedValueRollback<bool> busy(running, true);
        auto result = call(type, data);
        return {result["requestStatus"].toObject()["result"].toBool() ? 200 : 422, result};
    }
    if (!valid)
        return storage();
    auto tasks = entries();
    if (op == "tasks") {
        Object visible;
        for (auto key : tasks.keys()) {
            auto item = tasks[key].toObject();
            if (!automation || item["role"] == "automation") {
                item.remove("history");
                visible[key] = item;
            }
        }
        return {200, {{"tasks", visible}}};
    }
    if (!QRegularExpression("^[a-zA-Z0-9_-]{1,64}$").match(id).hasMatch())
        return error(400, "id");
    auto task = tasks[id].toObject();
    if (automation && !task.isEmpty() && task["role"] != "automation")
        return error(403, "forbidden");
    if (op == "create") {
        if (!task.isEmpty())
            return task["spec"] == data && task["role"] == role ? Reply{200, task}
                                                                : error(409, "id_conflict");
        if (state["deleted"].toObject().contains(id))
            return error(409, "retired_id");
        if (tasks.size() >= 64)
            return error(409, "capacity");
        task = {{"role", role}, {"history", Array{}}};
    } else if (task.isEmpty())
        return error(404, "missing");
    if (op == "get")
        return {200, task};
    if (op == "delete") {
        auto changed = state;
        auto deleted = state["deleted"].toObject();
        if (deleted.size() >= 4096)
            return error(409, "retirement_capacity");
        deleted[id] = true;
        tasks.remove(id);
        changed["deleted"] = deleted;
        changed["tasks"] = tasks;
        return commit(changed) ? Reply{200, {{"deleted", id}}} : storage();
    }
    if (op == "run") {
        if (!armed() || !task["enabled"].toBool())
            return error(409, "disabled");
        return execute(id, now, true);
    }
    if (!armed() && op != "disable")
        return error(409, "disarmed");
    if (op == "create" || op == "edit") {
        auto reason = validate(data, automation);
        if (!reason.isEmpty())
            return error(reason == "forbidden" ? 403 : 400, reason);
        if (op == "edit" && task["spec"] == data)
            return {200, task};
        task["spec"] = data;
        task["role"] = role;
        task["enabled"] = data.value("enabled").toBool(op == "create" || task["enabled"].toBool());
    } else if (op == "enable" || op == "disable") {
        if (task["enabled"] == (op == "enable"))
            return {200, task};
        task["enabled"] = op == "enable";
    } else
        return error(400, "operation");
    if (task["enabled"].toBool()) {
        advance(task, now, true);
        if (!task["enabled"].toBool() || parse(task["next"].toString()) <= now)
            return error(409, "expired");
    } else
        task["next"] = "";
    return put(id, task) ? Reply{200, task} : storage();
}

Reply Tasks::execute(QString id, QDateTime now, bool manual) {
    auto task = entries()[id].toObject();
    auto spec = task["spec"].toObject();
    auto history = task["history"].toArray();
    auto due = parse(task["next"].toString());
    QElapsedTimer elapsed;
    elapsed.start();
    if (manual && now >= due)
        return error(409, "already_due");
    auto cutoff = due.addSecs(spec.value("deadlineSeconds").toInt(15));
    bool skip = !manual && (!armed() || now > cutoff);
    Object event{{"at", utc(now)},
                 {"due", manual ? utc(now) : utc(due)},
                 {"manual", manual},
                 {"result", skip ? "missed" : "unknown"}};
    if (!manual)
        advance(task, now, false);
    if (history.size() >= 12)
        history.removeFirst();
    history.append(event);
    task["history"] = history;
    // Commit the claim and the next occurrence before touching OBS. On a crash
    // the existing unknown record is final and the occurrence cannot be retried.
    if (!put(id, task))
        return storage();
    if (skip)
        return {200, event};
    QScopedValueRollback<bool> busy(running, true);
    QScopedValueRollback<bool> scheduled(sequence, true);
    Array results;
    event["result"] = "success";
    for (auto s : spec["steps"].toArray()) {
        if (!manual && now.addMSecs(elapsed.elapsed()) > cutoff) {
            event["result"] = results.isEmpty() ? "missed" : "failure";
            break;
        }
        if (!armed()) {
            event["result"] = "disarmed";
            break;
        }
        auto step = s.toObject();
        auto result = call(step["requestType"].toString(), step["requestData"].toObject());
        auto status = result["requestStatus"].toObject();
        results.append(status["code"].toInt());
        if (!status["result"].toBool()) {
            event["result"] = status.isEmpty() ? "unknown" : "failure";
            break;
        }
    }
    event["codes"] = results;
    history.replace(history.size() - 1, event);
    task["history"] = history;
    if (!put(id, task))
        return error(500, "result_write_failed", "unknown");
    return {event["result"] == "success" ? 200 : 422, event};
}

void Tasks::tick(QDateTime now) {
    if (!valid || running)
        return;
    QString earliest;
    QDateTime due;
    for (auto id : entries().keys()) {
        auto task = entries()[id].toObject();
        auto next = parse(task["next"].toString());
        if (task["enabled"].toBool() && next <= now && (!due.isValid() || next < due)) {
            earliest = id;
            due = next;
        }
    }
    if (!earliest.isEmpty())
        execute(earliest, now, false);
}
