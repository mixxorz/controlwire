#pragma once

#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QLockFile>
#include <functional>

using Object = QJsonObject;
using Array = QJsonArray;
using Call = std::function<Object(QString, Object)>;

struct Reply {
    int status;
    Object body;
};

bool saveJson(const QString &path, const Object &value);
QString utc(QDateTime time);
QDateTime nextWeekly(Object schedule, QDateTime after);
bool routine(const QString &type);
Reply error(int status, QString reason, QString outcome = "not_dispatched");

class Tasks {
  public:
    Tasks(QString path, QStringList supported, Call call);
    bool healthy() const { return valid; }
    bool armed() const { return valid && state["armed"].toBool(); }
    bool arm(bool value);
    bool inSequence() const { return sequence; }
    Reply handle(Object message, QDateTime now);
    void tick(QDateTime now);
    Object entries() const { return state["tasks"].toObject(); }

  private:
    QString path;
    QLockFile lock;
    QStringList supported;
    Call call;
    Object state;
    bool valid = false;
    bool running = false;
    bool sequence = false;
    bool commit(Object changed);
    bool put(QString id, Object task);
    Reply execute(QString id, QDateTime now, bool manual);
    QString validate(Object spec, bool automation) const;
};
