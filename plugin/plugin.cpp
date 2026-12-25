#include <obs-module.h>
#include <obs-frontend-api.h>
#include "obs-websocket-api.h"
#include "tasks.hpp"
#include "mute-guard.hpp"
#include <QScopedValueRollback>

#include <QAction>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFormLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QPointer>
#include <QPushButton>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QTimer>
#include <QSslSocket>
#include <QSslConfiguration>
#include <QWebSocket>
#include <memory>

OBS_DECLARE_MODULE()
MODULE_EXPORT const char *obs_module_name() { return "ControlWire"; }
MODULE_EXPORT const char *obs_module_description() { return "Remote Control for OBS Studio"; }

namespace {
// Same v3 proc and ownership contract as obs_websocket_call_request.
// Supply raw JSON because obs_data_t silently loses arrays of primitives.
Object request(QString type, Object data) {
    auto name = type.toUtf8();
    auto payload = QJsonDocument(data).toJson(QJsonDocument::Compact);
    calldata_t cd{};
    calldata_set_string(&cd, "request_type", name.constData());
    calldata_set_string(&cd, "request_data", payload.constData());
    proc_handler_call(_ph, "call_request", &cd);
    auto response = static_cast<obs_websocket_request_response *>(calldata_ptr(&cd, "response"));
    calldata_free(&cd);
    if (!response)
        return {{"error", "obs_unavailable"}, {"outcome", "unknown"}};
    Object status{{"code", int(response->status_code)}, {"result", response->status_code == 100}};
    if (response->comment)
        status["comment"] = QString::fromUtf8(response->comment);
    Object result{{"requestStatus", status}};
    if (response->response_data)
        result["responseData"] = QJsonDocument::fromJson(response->response_data).object();
    obs_websocket_request_response_free(response);
    return result;
}

bool validConfig(Object config) {
    QUrl url(config["origin"].toString(), QUrl::StrictMode);
    bool secure = url.scheme() == "wss";
#ifdef CW_LOOPBACK
    secure = secure || (url.scheme() == "ws" && url.host() == "127.0.0.1");
#endif
    return secure && url.isValid() && !url.host().isEmpty() && !url.hasQuery() && !url.hasFragment() &&
           url.userInfo().isEmpty() && (url.path().isEmpty() || url.path() == "/") &&
           QRegularExpression("^[A-Za-z0-9_-]{1,64}\\z").match(config["device"].toString()).hasMatch() &&
           QRegularExpression("^[A-Za-z0-9_-]{43}\\z").match(config["token"].toString()).hasMatch();
}

// All timers, socket callbacks, UI changes and OBS calls stay on OBS's Qt
// thread. There are no background callbacks to join at module teardown.
class Panel final : public QDialog {
    QDir dir;
    MuteGuard guard;
    QWebSocket socket;
    QTimer retry, watchdog, heartbeat, clock;
    int backoff = 1;
    Object config;
    std::unique_ptr<Tasks> tasks;
    QLineEdit origin, device, token;
    QLabel status, notice;
    QListWidget list;
    QPushButton safety;
    Object shown;
    bool waiting = false;
    QString failure, lastLogged;

  public:
    Panel(QWidget *parent) : QDialog(parent) {
        setWindowTitle("ControlWire");
        resize(590, 440);
        auto form = new QFormLayout(this);
        form->addRow(new QLabel("<b>ControlWire</b> &nbsp; Remote Control for OBS Studio"));
        status.setText("Waiting for the built-in obs-websocket API (v3)");
        form->addRow(&status);
        origin.setPlaceholderText("wss://controlwire.example.workers.dev");
        token.setEchoMode(QLineEdit::Password);
        form->addRow("Gateway", &origin);
        form->addRow("Device ID", &device);
        form->addRow("Device token", &token);
        auto save = new QPushButton("Save and connect");
        form->addRow(save);
        form->addRow(new QLabel("<b>Scheduled Tasks</b> &nbsp; Next occurrence in UTC"));
        form->addRow(&list);
        auto cancel = new QPushButton("Cancel selected task permanently");
        form->addRow(cancel);
        form->addRow(&safety);
        form->addRow(&notice);
        notice.setWordWrap(true);
        safety.setEnabled(false);
        cancel->setEnabled(false);
        save->setEnabled(false);
        auto path = obs_module_config_path("");
        if (!path)
            return;
        dir = QDir(QString::fromUtf8(path));
        bfree(path);
        if (!dir.mkpath(".")) {
            notice.setText("Cannot create plugin storage");
            return;
        }
        QFile file(dir.filePath("device.json"));
        if (file.open(QIODevice::ReadOnly))
            config = QJsonDocument::fromJson(file.readAll()).object();
        origin.setText(config["origin"].toString());
        connect(&origin, &QLineEdit::textEdited, &token, &QLineEdit::clear);
        device.setText(config["device"].toString());
        token.setText(config["token"].toString());
        connect(save, &QPushButton::clicked, this, [this] {
            Object next{{"origin", origin.text().trimmed()},
                        {"device", device.text().trimmed()},
                        {"token", token.text().trimmed()}};
            if (!validConfig(next)) {
                notice.setText("Check the WSS origin, device ID and device credential.");
                return;
            }
            if (!saveJson(dir.filePath("device.json"), next)) {
                notice.setText("Could not save credentials.");
                return;
            }
            config = next;
            notice.clear();
            socket.abort();
            retry.stop();
            backoff = 1;
            dial();
        });
        connect(&safety, &QPushButton::clicked, this, [this] {
            if (tasks->armed())
                tasks->arm(false);
            else
                tasks->arm(true);
            refresh();
        });
        connect(cancel, &QPushButton::clicked, this, [this] {
            if (!list.currentItem())
                return;
            auto id = list.currentItem()->data(Qt::UserRole).toString();
            auto response = tasks->handle({{"role", "operator"}, {"op", "delete"}, {"id", id}},
                                          QDateTime::currentDateTimeUtc());
            if (response.status != 200)
                notice.setText("Could not cancel. Disarm and check local state.");
            refresh();
        });
        retry.setSingleShot(true);
        watchdog.setSingleShot(true);
        connect(&retry, &QTimer::timeout, this, &Panel::dial);
        connect(&watchdog, &QTimer::timeout, this, [this] {
            failure = "Connection timed out";
            socket.abort();
            reconnect();
        });
        connect(&heartbeat, &QTimer::timeout, this, [this] {
            if (waiting) {
                failure = "Heartbeat timed out";
                socket.abort();
                reconnect();
                return;
            }
            backoff = 1;
            waiting = true;
            socket.ping();
        });
        connect(&socket, &QWebSocket::pong, this, [this] { waiting = false; });
        socket.setMaxAllowedIncomingFrameSize(65536);
        socket.setMaxAllowedIncomingMessageSize(65536);
        connect(&socket, &QWebSocket::connected, this, [this] {
            watchdog.stop();
            retry.stop();
            waiting = false;
            heartbeat.start(30000);
            lastLogged.clear();
            blog(LOG_INFO, "[ControlWire] Gateway connected");
            status.setText("Connected");
        });
        connect(&socket, &QWebSocket::disconnected, this, &Panel::reconnect);
        connect(&socket, &QWebSocket::sslErrors, this, [this](const QList<QSslError> &errors) {
            if (!errors.isEmpty())
                failure = QString("TLS certificate validation failed (code %1)").arg(int(errors.first().error()));
        });
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        connect(&socket, &QWebSocket::errorOccurred, this, [this] { reconnect(); });
#else
        connect(&socket, qOverload<QAbstractSocket::SocketError>(&QWebSocket::error), this,
                [this] { reconnect(); });
#endif
        connect(&socket, &QWebSocket::textMessageReceived, this, [this](const QString &frame) {
            auto m = QJsonDocument::fromJson(frame.toUtf8()).object();
            auto cid = m["cid"].toString();
            if (cid.size() != 36)
                return;
            auto now = QDateTime::currentDateTimeUtc();
            checkOverride();
            auto res = m["expires"].toInteger() <= now.toMSecsSinceEpoch() ? error(409, "expired")
                                                                           : tasks->handle(m, now);
            auto bytes = QJsonDocument(Object{{"cid", cid}, {"status", res.status}, {"body", res.body}})
                             .toJson(QJsonDocument::Compact);
            if (bytes.size() > 512 * 1024)
                bytes = QJsonDocument(
                            Object{{"cid", cid},
                                   {"status", 413},
                                   {"body", Object{{"error", "response_limit"}, {"outcome", "unknown"}}}})
                            .toJson(QJsonDocument::Compact);
            if (socket.bytesToWrite() > 1024 * 1024) {
                socket.abort();
                return;
            }
            socket.sendTextMessage(QString::fromUtf8(bytes));
            refresh();
        });
        connect(&clock, &QTimer::timeout, this, [this, save, cancel] {
            if (!tasks) {
                clock.setInterval(2000);
                if (obs_websocket_get_api_version() < 3)
                    return;
                auto versions = request("GetVersion", {})["responseData"].toObject();
                auto supported = versions["availableRequests"].toArray().toVariantList();
                if (supported.isEmpty())
                    return;
                clock.setInterval(250);
                QStringList names;
                for (auto v : supported)
                    names << v.toString();
                tasks = std::make_unique<Tasks>(
                    dir.filePath("tasks.json"), names, [this](QString type, Object data) {
                        checkOverride();
                        if (tasks->inSequence() && !tasks->armed())
                            return Object{{"requestStatus", Object{{"result", false}, {"code", 0}}}};
                        QScopedValueRollback<bool> scheduled(MuteGuard::scheduledMute,
                                                             tasks->inSequence() && type == "SetInputMute");
                        return request(type, data);
                    });
                blog(LOG_INFO, "[ControlWire] In-process API ready (%d requests)", int(names.size()));
                save->setEnabled(true);
                cancel->setEnabled(true);
                dial();
            }
            checkOverride();
            tasks->tick(QDateTime::currentDateTimeUtc());
            refresh();
        });
        clock.start(250);
    }
    ~Panel() override {
        socket.disconnect(this);
        socket.abort();
    }

  private:
    void checkOverride() {
        if (guard.consume() && tasks->armed()) {
            tasks->arm(false);
            notice.setText(
                "A watched input was muted outside a sequence. Review pending unmutes before rearming.");
        }
    }
    void refresh() {
        checkOverride();
        guard.sync(tasks->armed() ? tasks->entries() : Object{});
        safety.setEnabled(tasks->healthy());
        safety.setText(!tasks->healthy() ? "Disarmed • Storage unavailable"
                       : tasks->armed()  ? "Disarm schedules and remote changes"
                                         : "Disarmed • Arm schedules and remote changes");
        auto items = tasks->entries();
        if (shown == items)
            return;
        shown = items;
        list.clear();
        for (auto key : items.keys()) {
            auto task = items[key].toObject();
            auto steps = task["spec"].toObject()["steps"].toArray();
            QStringList names;
            for (auto step : steps) {
                auto obj = step.toObject(), data = obj["requestData"].toObject();
                auto desc = obj["requestType"].toString();
                if (desc == "SetInputMute")
                    desc = (data["inputMuted"].toBool() ? QString("Mute ") : QString("Unmute ")) +
                           data["inputName"].toString(data["inputUuid"].toString());
                if (desc == "SetCurrentProgramScene")
                    desc += " " + data["sceneName"].toString();
                names << desc;
            }
            auto hist = task["history"].toArray();
            auto last =
                hist.isEmpty() ? QString() : " • Last: " + hist.last().toObject()["result"].toString();
            auto line = key + " • " +
                        (task["enabled"].toBool() ? task["next"].toString() : QString("Disabled")) + last +
                        "\n" + names.join(" → ");
            auto item = new QListWidgetItem(line, &list);
            item->setData(Qt::UserRole, key);
        }
    }
    void reconnect() {
        heartbeat.stop();
        watchdog.stop();
        if (retry.isActive())
            return;
        // Never print Qt's raw error, peer-supplied text, URLs or headers.
        if (failure.isEmpty()) {
            const auto detail = socket.errorString();
            if (detail.startsWith("QWebSocketPrivate::processHandshake: Unsupported WWW-Authenticate"))
                failure = "HTTP 401 - check device token";
            else if (detail.startsWith("QWebSocketPrivate::processHandshake: Unhandled http status code: 403 "))
                failure = "HTTP 403 - check device ID, role or access policy";
            else if (socket.error() == QAbstractSocket::HostNotFoundError)
                failure = "DNS lookup failed - check gateway";
            else if (socket.error() == QAbstractSocket::SslHandshakeFailedError)
                failure = "TLS handshake failed - check trust and system clock";
            else
                failure = QString("Gateway disconnected (socket error %1)").arg(int(socket.error()));
        }
        if (failure != lastLogged) {
            blog(LOG_WARNING, "[ControlWire] %s. Retrying.", qPrintable(failure));
            lastLogged = failure;
        }
        status.setText(failure + " • Retrying");
        retry.start(backoff * 1000 + int(QRandomGenerator::global()->bounded(1000)));
        backoff = qMin(60, backoff * 2);
    }
    void dial() {
        if (!validConfig(config)) {
            status.setText("Not paired");
            return;
        }
        if (socket.state() != QAbstractSocket::UnconnectedState)
            socket.abort();
        failure.clear();
        QUrl url(config["origin"].toString());
        if (url.scheme() == "wss" && !QSslSocket::supportsSsl()) {
            failure = "TLS unavailable - reinstall the complete plugin";
            reconnect();
            return;
        }
        if (url.scheme() == "wss") {
            auto tls = QSslConfiguration::defaultConfiguration();
            tls.setPeerVerifyMode(QSslSocket::VerifyPeer);
            socket.setSslConfiguration(tls);
        }
        url.setPath("/v1/devices/" + config["device"].toString() + "/connect");
        QNetworkRequest req(url);
        req.setRawHeader("User-Agent", "ControlWire/0.1.0");
        req.setRawHeader("Authorization", "Bearer " + config["token"].toString().toUtf8());
        status.setText("Connecting…");
        watchdog.start(12000);
        socket.open(req);
    }
};

QPointer<Panel> panel;
void event(enum obs_frontend_event e, void *) {
    if (e == OBS_FRONTEND_EVENT_FINISHED_LOADING && !panel) {
        panel = new Panel(static_cast<QMainWindow *>(obs_frontend_get_main_window()));
        auto action = static_cast<QAction *>(obs_frontend_add_tools_menu_qaction("ControlWire"));
        QObject::connect(action, &QAction::triggered, panel.data(), [] {
            panel->show();
            panel->raise();
            panel->activateWindow();
        });
    } else if (e == OBS_FRONTEND_EVENT_EXIT)
        delete panel.data();
}
} // namespace

bool obs_module_load() {
    obs_frontend_add_event_callback(event, nullptr);
    return true;
}
void obs_module_unload() {
    obs_frontend_remove_event_callback(event, nullptr);
    delete panel.data();
}
