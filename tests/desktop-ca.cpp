// Test-only sibling module. Scope trust to one OBS process, without touching
// the system keychain or changing certificate checks in the shipping plugin.
#include <obs-module.h>
#include <QSslConfiguration>
#include <QSslCertificate>
#include <QFile>

OBS_DECLARE_MODULE()
bool obs_module_load() { return true; }

void obs_module_post_load() {
    const auto ca = qEnvironmentVariable("CW_TEST_CA");
    auto config = QSslConfiguration::defaultConfiguration();
    QFile cert(ca);
    if (ca.isEmpty() || !cert.open(QIODevice::ReadOnly))
        return;
    const QSslCertificate anchor(cert.readAll());
    if (!anchor.isNull()) {
        config.setCaCertificates({anchor});
        QSslConfiguration::setDefaultConfiguration(config);
        blog(LOG_INFO, "[CW test] Added ephemeral CA");
    }
}
