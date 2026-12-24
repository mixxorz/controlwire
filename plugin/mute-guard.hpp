#pragma once
#include "tasks.hpp"
#include <obs.hpp>
#include <QHash>
#include <atomic>

// OBS can emit "mute" from a non-Qt thread. Never run a task, access the
// frontend, take a file lock or modify widgets inside a signal callback.
class MuteGuard {
    QHash<QString, OBSWeakSource> watched;
    std::atomic<bool> overridePending{false};
    static void muted(void *ptr, calldata_t *data) {
        if (calldata_bool(data, "muted") && !scheduledMute)
            static_cast<MuteGuard *>(ptr)->overridePending.store(true);
    }
    void disconnect(OBSWeakSource weak) {
        auto source = OBSGetStrongRef(weak);
        if (source)
            signal_handler_disconnect(obs_source_get_signal_handler(source), "mute", muted, this);
    }

  public:
    inline static thread_local bool scheduledMute = false;
    ~MuteGuard() {
        for (auto weak : watched)
            disconnect(weak);
    }
    bool consume() { return overridePending.exchange(false); }
    void sync(const Object &tasks) {
        QHash<QString, OBSWeakSource> next;
        for (auto entry : tasks) {
            auto task = entry.toObject();
            if (!task["enabled"].toBool())
                continue;
            for (auto step : task["spec"].toObject()["steps"].toArray()) {
                auto obj = step.toObject(), data = obj["requestData"].toObject();
                if (obj["requestType"] != "SetInputMute" || data["inputMuted"] != false)
                    continue;
                auto uuid = data["inputUuid"].toString().toUtf8();
                auto name = data["inputName"].toString().toUtf8();
                OBSSourceAutoRelease source = uuid.isEmpty() ? obs_get_source_by_name(name.constData())
                                                             : obs_get_source_by_uuid(uuid.constData());
                if (!source)
                    continue;
                auto key = QString::fromUtf8(obs_source_get_uuid(source));
                if (next.contains(key))
                    continue;
                auto weak = OBSGetWeakRef(source.Get());
                if (!watched.contains(key) || watched[key].Get() != weak.Get()) {
                    if (watched.contains(key))
                        disconnect(watched[key]);
                    signal_handler_connect(obs_source_get_signal_handler(source), "mute", muted, this);
                }
                next.insert(key, weak);
            }
        }
        for (auto it = watched.cbegin(); it != watched.cend(); ++it)
            if (!next.contains(it.key()))
                disconnect(it.value());
        watched = next;
    }
};
