// OBS resolves a module's imports *before* calling obs_module_load. Only
// depend on public Qt Core here. Qt WebSockets needs an exact private ABI.
#include <obs-module.h>
#include <util/platform.h>
#include <QDir>
#include <QFileInfo>
#include <QPluginLoader>
#include <QSslSocket>

OBS_DECLARE_MODULE()
MODULE_EXPORT const char *obs_module_name() { return "ControlWire"; }
MODULE_EXPORT const char *obs_module_description() { return "Remote Control for OBS Studio"; }

namespace {
void *runtime = nullptr;
void (*shutdownRuntime)() = nullptr;
}

bool obs_module_load() {
    const auto version = QString::fromLatin1(qVersion());
    if (version != "6.8.3" && version != "6.11.1") {
        blog(LOG_ERROR, "[ControlWire] Unsupported OBS Qt %s. Install a matching ControlWire build.", qVersion());
        return false;
    }
    const auto binary = QString::fromUtf8(obs_get_module_binary_path(obs_current_module()));
#ifdef __APPLE__
    const auto relative = "../Resources/controlwire/" + version + "/controlwire-core.dylib";
#else
    const auto relative = "controlwire/" + version + "/controlwire-core.dll";
#endif
    const auto path = QDir::cleanPath(QFileInfo(binary).absoluteDir().filePath(relative)).toUtf8();
    // OBS ships Qt Network without a TLS provider. Load only this
    // versioned backend by absolute path, never extend Qt's global plugin paths.
    // QPluginLoader keeps its instance alive until application shutdown.
    if (QSslSocket::availableBackends().isEmpty()) {
#ifdef __APPLE__
        const auto backend = "tls/libqsecuretransportbackend.dylib";
#else
        const auto backend = "tls/qschannelbackend.dll";
#endif
        QPluginLoader tls(QFileInfo(QString::fromUtf8(path)).absoluteDir().filePath(backend));
        if (!tls.instance())
            blog(LOG_WARNING, "[ControlWire] Cannot load the Qt %s TLS plugin. Reinstall the entire package.", qVersion());
    }
    if (QSslSocket::supportsSsl())
        blog(LOG_INFO, "[ControlWire] TLS backend %s", qPrintable(QSslSocket::activeBackend()));
    else
        blog(LOG_WARNING, "[ControlWire] No working TLS backend. WSS unavailable.");
    runtime = os_dlopen(path.constData());
    if (!runtime) {
        blog(LOG_ERROR, "[ControlWire] Cannot load Qt %s runtime. Install the complete package.", qVersion());
        return false;
    }
    auto setModule = reinterpret_cast<void (*)(obs_module_t *)>(os_dlsym(runtime, "obs_module_set_pointer"));
    auto start = reinterpret_cast<bool (*)()>(os_dlsym(runtime, "obs_module_load"));
    shutdownRuntime = reinterpret_cast<void (*)()>(os_dlsym(runtime, "obs_module_unload"));
    if (setModule && start && shutdownRuntime) {
        setModule(obs_current_module());
        if (start()) {
            blog(LOG_INFO, "[ControlWire] Loaded runtime for Qt %s", qVersion());
            return true;
        }
    }
    shutdownRuntime = nullptr;
    os_dlclose(runtime);
    runtime = nullptr;
    return false;
}

void obs_module_unload() {
    if (shutdownRuntime) {
        shutdownRuntime();
        shutdownRuntime = nullptr;
        os_dlclose(runtime);
        runtime = nullptr;
    }
}
