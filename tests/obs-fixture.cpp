// Isolated Linux test host only. This module is never installed or packaged.
// Trust one ephemeral local CA in the test process. Keep normal TLS validation.
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <QAction>
#include <QLineEdit>
#include <QDialog>
#include <QListWidget>
#include <QMainWindow>
#include <QPushButton>
#include <QSslConfiguration>
#include <QTimer>

OBS_DECLARE_MODULE()

static QTimer *timer;
static void event(obs_frontend_event e, void *) {
    if (e == OBS_FRONTEND_EVENT_EXIT) {
        delete timer;
        timer = nullptr;
    }
    if (e != OBS_FRONTEND_EVENT_FINISHED_LOADING || !qEnvironmentVariableIsSet("CW_TEST_PANEL"))
        return;
    auto window = static_cast<QMainWindow *>(obs_frontend_get_main_window());
    timer = new QTimer;
    QObject::connect(timer, &QTimer::timeout, window, [window] {
        for (auto dialog : window->findChildren<QDialog *>()) {
            if (dialog->windowTitle() != "ControlWire")
                continue;
            auto list = dialog->findChild<QListWidget *>();
            if (!list)
                continue;
            if (!dialog->isVisible())
                for (auto action : window->findChildren<QAction *>())
                    if (action->text() == "ControlWire")
                        action->trigger();
            if (!dialog->isVisible())
                continue;
            auto fields = dialog->findChildren<QLineEdit *>();
            if (fields.size() != 3)
                continue;
            if (fields.at(0)->text().isEmpty()) {
                for (auto button : dialog->findChildren<QPushButton *>())
                    if (button->text() == "Save and connect" && button->isEnabled()) {
                        fields.at(0)->setText(qEnvironmentVariable("CW_TEST_ORIGIN"));
                        fields.at(1)->setText("studio");
                        fields.at(2)->setText(qEnvironmentVariable("CW_TEST_DEVICE"));
                        button->click();
                        return;
                    }
            }
            auto cancel = list->findItems("cancel-cue ", Qt::MatchStartsWith);
            if (!cancel.isEmpty()) {
                list->setCurrentItem(cancel.first());
                for (auto button : dialog->findChildren<QPushButton *>())
                    if (button->text().startsWith("Cancel selected")) {
                        button->click();
                        return;
                    }
            }
            if (list->findItems("panel-cue ", Qt::MatchStartsWith).isEmpty())
                continue;
            for (auto button : dialog->findChildren<QPushButton *>())
                if (button->text().startsWith("Disarm schedules")) {
                    button->click();
                    timer->stop();
                    return;
                }
        }
    });
    timer->start(100);
}

bool obs_module_load() {
    auto ca = qEnvironmentVariable("CW_TEST_CA");
    auto config = QSslConfiguration::defaultConfiguration();
    if (ca.isEmpty() || !config.addCaCertificates(ca))
        return false;
    QSslConfiguration::setDefaultConfiguration(config);
    obs_frontend_add_event_callback(event, nullptr);
    return true;
}

void obs_module_unload() {
    obs_frontend_remove_event_callback(event, nullptr);
    delete timer;
}
