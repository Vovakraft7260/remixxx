#include "controllers/controllermanager.h"

#include <QSet>
#include <QThread>
#include <chrono>
#include <utility>

#include "control/controlobject.h"
#include "controllers/controller.h"
#include "controllers/controllerlearningeventfilter.h"
#include "controllers/controllermappinginfoenumerator.h"
#include "controllers/defs_controllers.h"
#include "mixer/playermanager.h"
#include "moc_controllermanager.cpp"
#include "util/cmdlineargs.h"
#include "util/compatibility/qmutex.h"
#include "util/duration.h"
#include "util/thread_affinity.h"
#include "util/time.h"

#ifdef __PORTMIDI__
#include "controllers/midi/portmidienumerator.h"
#endif

#ifdef __HSS1394__
#include "controllers/midi/hss1394enumerator.h"
#endif

#ifdef __HID__
#include "controllers/hid/hidenumerator.h"
#endif

#ifdef __BULK__
#include "controllers/bulk/bulkenumerator.h"
#endif

// http://developer.qt.nokia.com/wiki/Threads_Events_QObjects

// Poll every 1ms (where possible) for good controller response
#ifdef __LINUX__
// Many Linux distros ship with the system tick set to 250Hz so 1ms timer
// reportedly causes CPU hosage. See https://github.com/mixxxdj/mixxx/issues/6383
// rryan 6/2012
const mixxx::Duration ControllerManager::kPollInterval = mixxx::Duration::fromMillis(5);
#else
const mixxx::Duration ControllerManager::kPollInterval = mixxx::Duration::fromMillis(1);
#endif

namespace {
/// Strip slashes and spaces from device name, so that it can be used as config
/// key or a filename.
QString sanitizeDeviceName(QString name) {
    return name.replace(" ", "_").replace("/", "_").replace("\\", "_");
}

QFileInfo findMappingFile(const QString& pathOrFilename, const QStringList& paths) {
    QFileInfo fileInfo(pathOrFilename);
    if (fileInfo.isAbsolute()) {
        return fileInfo;
    }

    for (const QString& path : paths) {
        fileInfo = QFileInfo(QDir(path).absoluteFilePath(pathOrFilename));
        if (fileInfo.exists()) {
            return fileInfo;
        }
    }

    return QFileInfo();
}

// Legacy code referred to mappings as "presets", so "[ControllerPreset]" must be
// kept for backwards compatibility.
const QString kSettingsGroup = QLatin1String("[ControllerPreset]");

// A device may not be ready yet when it is announced
constexpr std::chrono::milliseconds kReconnectInterval(500);
constexpr int kReconnectAttempts = 10;

int controlValue(const QString& group, const QString& item) {
    const auto* pControl = ControlObject::getControl(
            ConfigKey(group, item), ControlFlag::AllowMissingOrInvalid);
    return pControl ? static_cast<int>(pControl->get()) : 0;
}

bool isAnyDeckPlaying() {
    const QString play = QStringLiteral("play");
    const int numDecks = controlValue(QStringLiteral("[App]"), QStringLiteral("num_decks"));
    for (int i = 0; i < numDecks; ++i) {
        if (controlValue(PlayerManager::groupForDeck(i), play) != 0) {
            return true;
        }
    }
    const int numSamplers = controlValue(
            QStringLiteral("[App]"), QStringLiteral("num_samplers"));
    for (int i = 0; i < numSamplers; ++i) {
        if (controlValue(PlayerManager::groupForSampler(i), play) != 0) {
            return true;
        }
    }
    return false;
}

} // anonymous namespace

QString firstAvailableFilename(QSet<QString>& filenames,
        const QString& originalFilename) {
    QString filename = originalFilename;
    int i = 1;
    while (filenames.contains(filename)) {
        i++;
        filename = QString("%1--%2").arg(originalFilename, QString::number(i));
    }
    filenames.insert(filename);
    return filename;
}

bool controllerCompare(Controller *a,Controller *b) {
    return a->getName() < b->getName();
}

ControllerManager::ControllerManager(UserSettingsPointer pConfig)
        : QObject(),
          m_pConfig(pConfig),
          // WARNING: Do not parent m_pControllerLearningEventFilter to
          // ControllerManager because the CM is moved to its own thread and runs
          // its own event loop.
          m_pControllerLearningEventFilter(new ControllerLearningEventFilter()),
          m_pollTimer(this),
          m_skipPoll(false),
          m_devicesSetUp(false) {
    qRegisterMetaType<std::shared_ptr<LegacyControllerMapping>>(
            "std::shared_ptr<LegacyControllerMapping>");

    // Create controller mapping paths in the user's home directory.
    QString userMappings = userMappingsPath(m_pConfig);
    if (!QDir(userMappings).exists()) {
        qDebug() << "Creating user controller mappings directory:" << userMappings;
        QDir().mkpath(userMappings);
    }

    m_pollTimer.setInterval(kPollInterval.toIntegerMillis());
    connect(&m_pollTimer, &QTimer::timeout, this, &ControllerManager::slotPollDevices);

    m_pThread = new QThread;
    m_pThread->setObjectName("Controller");

    // Moves all children (including the poll timer) to m_pThread
    moveToThread(m_pThread);

    // Controller processing needs to be prioritized since it can affect the
    // audio directly, like when scratching
    m_pThread->start(QThread::HighPriority);

    connect(this, &ControllerManager::requestInitialize, this, &ControllerManager::slotInitialize);
    connect(this,
            &ControllerManager::requestSetUpDevices,
            this,
            &ControllerManager::slotSetUpDevices);
    connect(this, &ControllerManager::requestShutdown, this, &ControllerManager::slotShutdown);

    // Signal that we should run slotInitialize once our event loop has started
    // up.
    emit requestInitialize(); // clazy:exclude=incorrect-emit
}

ControllerManager::~ControllerManager() {
    emit requestShutdown();
    m_pThread->wait();
    delete m_pThread;
    delete m_pControllerLearningEventFilter;
}

ControllerLearningEventFilter* ControllerManager::getControllerLearningEventFilter() const {
    return m_pControllerLearningEventFilter;
}

void ControllerManager::slotInitialize() {
    qDebug() << "ControllerManager:slotInitialize";

    // Initialize mapping info parsers. This object is only for use in the main
    // thread. Do not touch it from within ControllerManager.
    m_pMainThreadUserMappingEnumerator = QSharedPointer<MappingInfoEnumerator>(
            new MappingInfoEnumerator(userMappingsPath(m_pConfig)));
    m_pMainThreadSystemMappingEnumerator = QSharedPointer<MappingInfoEnumerator>(
            new MappingInfoEnumerator(resourceMappingsPath(m_pConfig)));

    // Instantiate all enumerators. Enumerators can take a long time to
    // construct since they interact with host MIDI APIs.
#ifdef __PORTMIDI__
    m_enumerators.append(new PortMidiEnumerator(m_pConfig));
#endif
#ifdef __HSS1394__
    m_enumerators.append(new Hss1394Enumerator());
#endif
#ifdef __BULK__
    m_enumerators.append(new BulkEnumerator());
#endif
#ifdef __HID__
    m_enumerators.append(new HidEnumerator());
#endif

    for (ControllerEnumerator* pEnumerator : std::as_const(m_enumerators)) {
        connect(pEnumerator,
                &ControllerEnumerator::deviceChangeDetected,
                this,
                [this, pEnumerator] { slotRescanDevices(pEnumerator); });
    }
}

void ControllerManager::slotShutdown() {
    stopPolling();

    // Clear m_enumerators before deleting the enumerators to prevent other code
    // paths from accessing them.
    auto locker = lockMutex(&m_mutex);
    QList<ControllerEnumerator*> enumerators = m_enumerators;
    m_enumerators.clear();
    locker.unlock();

    // Delete enumerators and they'll delete their Devices
    for (ControllerEnumerator* pEnumerator : enumerators) {
        delete pEnumerator;
    }

    // Stop the processor after the enumerators since the engines live in it
    m_pThread->quit();
}

void ControllerManager::updateControllerList() {
    // NOTE: This function is only called on startup, because queryDevices()
    // deletes all previous controllers. Devices that are plugged in later are
    // handled by slotRescanDevices(), which never deletes a controller, so that
    // dlgprefcontrollers has no dangling pointers.
    auto locker = lockMutex(&m_mutex);
    if (m_enumerators.isEmpty()) {
        qWarning() << "updateControllerList called but no enumerators have been added!";
        return;
    }
    QList<ControllerEnumerator*> enumerators = m_enumerators;
    locker.unlock();

    QList<Controller*> newDeviceList;
    for (ControllerEnumerator* pEnumerator : enumerators) {
        newDeviceList.append(pEnumerator->queryDevices());
    }

    locker.relock();
    if (newDeviceList != m_controllers) {
        m_controllers = newDeviceList;
        locker.unlock();
        emit devicesChanged();
    }
}

QList<Controller*> ControllerManager::getControllers() const {
    const auto locker = lockMutex(&m_mutex);
    return m_controllers;
}

QList<Controller*> ControllerManager::getControllerList(bool bOutputDevices, bool bInputDevices) {
    qDebug() << "ControllerManager::getControllerList";

    auto locker = lockMutex(&m_mutex);
    QList<Controller*> controllers = m_controllers;
    locker.unlock();

    // Create a list of controllers filtered to match the given input/output
    // options.
    QList<Controller*> filteredDeviceList;

    for (Controller* device : controllers) {
        if ((bOutputDevices == device->isOutputDevice()) ||
            (bInputDevices == device->isInputDevice())) {
            filteredDeviceList.push_back(device);
        }
    }
    return filteredDeviceList;
}

QString ControllerManager::getConfiguredMappingFileForDevice(const QString& name) {
    return m_pConfig->getValueString(ConfigKey(kSettingsGroup, sanitizeDeviceName(name)));
}

void ControllerManager::slotSetUpDevices() {
    qDebug() << "ControllerManager: Setting up devices";

    updateControllerList();
    const QList<Controller*> deviceList = getControllerList(false, true);
    for (Controller* pController : deviceList) {
        setUpController(pController);
    }

    pollIfAnyControllersOpen();

    m_devicesSetUp = true;
    const auto pendingRescans = std::exchange(m_pendingRescans, {});
    for (ControllerEnumerator* pEnumerator : pendingRescans) {
        slotRescanDevices(pEnumerator);
    }
}

void ControllerManager::setUpController(Controller* pController) {
    const QStringList mappingPaths(getMappingPaths(m_pConfig));
    QString name = pController->getName();

    if (pController->isOpen()) {
        pController->close();
    }

    // The filename for this device name.
    QString deviceName = sanitizeDeviceName(name);

    // Check if device is enabled
    if (!m_pConfig->getValue(ConfigKey("[Controller]", deviceName), 0)) {
        return;
    }

    // Check if device has a configured mapping
    QString mappingFilePath = getConfiguredMappingFileForDevice(deviceName);
    if (mappingFilePath.isEmpty()) {
        return;
    }

    qDebug() << "Searching for controller mapping" << mappingFilePath
             << "in paths:" << mappingPaths.join(",");
    QFileInfo mappingFile = findMappingFile(mappingFilePath, mappingPaths);
    if (!mappingFile.exists()) {
        qDebug() << "Could not find" << mappingFilePath << "in any mapping path.";
        return;
    }

    std::shared_ptr<LegacyControllerMapping> pMapping =
            LegacyControllerMappingFileHandler::loadMapping(
                    mappingFile, resourceMappingsPath(m_pConfig));

    if (!pMapping) {
        return;
    }
    pMapping->loadSettings(m_pConfig, pController->getName());

    // This runs on the main thread but LegacyControllerMapping is not thread safe, so clone it.
    pController->setMapping(std::move(pMapping));

    // If we are in safe mode, skip opening controllers.
    if (CmdlineArgs::Instance().getSafeMode()) {
        qDebug() << "We are in safe mode -- skipping opening controller.";
        return;
    }

    qDebug() << "Opening controller:" << name;

    if (!openMappedController(pController)) {
        qWarning() << "There was a problem opening" << name;
    }
}

bool ControllerManager::openMappedController(Controller* pController) {
    ControllerReconnectState* pState = pController->reconnectState();
    if (isAnyDeckPlaying()) {
        pState->startTakeover();
    } else {
        // Nothing to hear, so Mixxx can follow the knobs and faders right away.
        pState->stopTakeover();
    }

    const bool resume = m_resumableControllers.contains(pController);
    pState->setWritesSuppressed(resume);
    const bool success = pController->open(m_pConfig->getResourcePath()) == 0;
    if (success && m_devicesSetUp) {
        // On startup nothing is loaded or playing, so mappings usually don't
        // care about lights that have to be on already. Just show the current
        // state, don't let the script react to it.
        pState->setWritesSuppressed(true);
        pController->refreshFeedback();
    }
    pState->setWritesSuppressed(false);

    if (success) {
        m_resumableControllers.remove(pController);
        pController->m_waitingForReconnect.store(false);
    }
    return success;
}

void ControllerManager::suspendUnpluggedController(Controller* pController) {
    if (!pController->isOpen()) {
        return;
    }
    qInfo() << "Controller" << pController->getName()
            << "was unplugged, waiting for it to come back";
    pController->releaseHeldButtons();

    ControllerReconnectState* pState = pController->reconnectState();
    pState->setWritesSuppressed(true);
    pController->m_waitingForReconnect.store(true);
    pController->close();
    pState->setWritesSuppressed(false);

    m_resumableControllers.insert(pController);
}

void ControllerManager::reconnectController(Controller* pController, int remainingAttempts) {
    if (m_enumerators.isEmpty()) {
        // Shutting down, the controllers are deleted already.
        return;
    }
    if (!pController->isWaitingForReconnect() || !pController->isConnected() ||
            pController->isOpen()) {
        return;
    }
    if (openMappedController(pController)) {
        qInfo() << "Controller" << pController->getName() << "is connected again";
    } else if (remainingAttempts > 0) {
        QTimer::singleShot(kReconnectInterval, this, [this, pController, remainingAttempts] {
            reconnectController(pController, remainingAttempts - 1);
        });
    } else {
        qWarning() << "Could not open" << pController->getName() << "after it was plugged in";
    }
    pollIfAnyControllersOpen();
}

void ControllerManager::slotRescanDevices(ControllerEnumerator* pEnumerator) {
    DEBUG_ASSERT_QOBJECT_THREAD_AFFINITY(this);
    if (!m_devicesSetUp) {
        m_pendingRescans.insert(pEnumerator);
        return;
    }

    const ControllerEnumerator::DeviceChanges changes = pEnumerator->rescanDevices();
    for (Controller* pController : changes.removed) {
        suspendUnpluggedController(pController);
    }
    for (Controller* pController : changes.returned) {
        // If it was unplugged only briefly, it is still open. The device has
        // lost its state, though.
        suspendUnpluggedController(pController);
        reconnectController(pController, kReconnectAttempts);
    }
    for (Controller* pController : changes.added) {
        qInfo() << "Found new controller" << pController->getName();
        setUpController(pController);
    }

    if (!changes.added.isEmpty()) {
        auto locker = lockMutex(&m_mutex);
        m_controllers.append(changes.added);
        locker.unlock();
        emit devicesChanged();
    }
    pollIfAnyControllersOpen();
}

void ControllerManager::pollIfAnyControllersOpen() {
    auto locker = lockMutex(&m_mutex);
    QList<Controller*> controllers = m_controllers;
    locker.unlock();

    bool shouldPoll = false;
    for (Controller* pController : controllers) {
        if (pController->isOpen() && pController->isPolling()) {
            shouldPoll = true;
        }
    }
    if (shouldPoll) {
        startPolling();
    } else {
        stopPolling();
    }
}

void ControllerManager::startPolling() {
    // Start the polling timer.
    if (!m_pollTimer.isActive()) {
        m_pollTimer.start();
        qDebug() << "Controller polling started.";
    }
}

void ControllerManager::stopPolling() {
    m_pollTimer.stop();
    qDebug() << "Controller polling stopped.";
}

void ControllerManager::slotPollDevices() {
    // Note: this function is called from a high priority thread which
    // may stall the GUI or may reduce the available CPU time for other
    // High Priority threads like caching reader or broadcasting more
    // then desired, if it is called endless loop like.
    //
    // This especially happens if a controller like the 3x Speed
    // Stanton SCS.1D emits more massages than Mixxx is able to handle
    // or a controller like Hercules RMX2 goes wild. In such a case the
    // receive buffer is stacked up every call to insane values > 500 messages.
    //
    // To avoid this we pick here a strategies similar like the audio
    // thread. In case pollDevice() takes longer than a call cycle
    // we are cooperative a skip the next cycle to free at least some
    // CPU time
    //
    // Some random test data from a i5-3317U CPU @ 1.70GHz Running
    // Ubuntu Trusty:
    // * Idle poll: ~5 µs.
    // * 5 messages burst (full midi bandwidth): ~872 µs.

    if (m_skipPoll) {
        // skip poll in overload situation
        m_skipPoll = false;
        //qDebug() << "ControllerManager::pollDevices() skip";
        return;
    }

    mixxx::Duration start = mixxx::Time::elapsed();
    for (Controller* pDevice : std::as_const(m_controllers)) {
        if (pDevice->isOpen() && pDevice->isPolling()) {
            pDevice->poll();
        }
    }

    mixxx::Duration duration = mixxx::Time::elapsed() - start;
    if (duration > kPollInterval) {
        m_skipPoll = true;
    }
    //qDebug() << "ControllerManager::pollDevices()" << duration << start;
}

void ControllerManager::openController(Controller* pController) {
    DEBUG_ASSERT_QOBJECT_THREAD_AFFINITY(this);
    if (!pController) {
        return;
    }
    if (pController->isOpen()) {
        pController->close();
    }
    if (!pController->isConnected()) {
        // Enabled in the preferences while it is unplugged. It is opened as
        // soon as it is back.
        pController->m_waitingForReconnect.store(true);
        m_pConfig->setValue(
                ConfigKey("[Controller]", sanitizeDeviceName(pController->getName())), 1);
        return;
    }
    const int result = pController->open(m_pConfig->getResourcePath());
    pollIfAnyControllersOpen();

    // If successfully opened the device, apply the mapping and save the
    // preference setting.
    if (result == 0) {
        // Update configuration to reflect controller is enabled.
        m_pConfig->setValue(
                ConfigKey("[Controller]", sanitizeDeviceName(pController->getName())), 1);
    }
}

void ControllerManager::closeController(Controller* pController) {
    DEBUG_ASSERT_QOBJECT_THREAD_AFFINITY(this);
    if (!pController) {
        return;
    }
    // The user has changed something, so set it up from scratch next time
    m_resumableControllers.remove(pController);
    pController->m_waitingForReconnect.store(false);
    pController->reconnectState()->stopTakeover();
    if (pController->isOpen() || pController->isConnected()) {
        pController->close();
    }
    pollIfAnyControllersOpen();
    // Update configuration to reflect controller is disabled.
    m_pConfig->setValue(
            ConfigKey("[Controller]", sanitizeDeviceName(pController->getName())), 0);
}

// This needs to be called in a Qt::BlockingQueuedConnection so that the
// signaling thread can't alter the LegacyControllerMapping during applying
void ControllerManager::slotApplyMapping(Controller* pController,
        std::shared_ptr<LegacyControllerMapping> pMapping,
        bool bEnabled) {
    VERIFY_OR_DEBUG_ASSERT(pController) {
        qWarning() << "slotApplyMapping got invalid controller!";
        return;
    }

    closeController(pController);
    ConfigKey key(kSettingsGroup, sanitizeDeviceName(pController->getName()));
    if (!pMapping) {
        // Unset the controller mapping for this controller
        pController->setMapping(nullptr);
        m_pConfig->remove(key);
        emit mappingApplied(false);
        return;
    }

    VERIFY_OR_DEBUG_ASSERT(!pMapping->isDirty()) {
        qWarning() << "Mapping is dirty, changes might be lost on restart!";
    }

    // Save the file path/name in the config so it can be auto-loaded at
    // startup next time
    m_pConfig->set(key, pMapping->filePath());

    pController->setMapping(std::move(pMapping));

    if (bEnabled) {
        emit mappingApplied(pController->isMappable());
    } else {
        emit mappingApplied(false);
        return;
    }

    // Note: openController() may call ControllerRenderingEngine::setup()
    // Which has a blocking invokeMethod() call for QOffscreenSurface::create()
    // That why we need to return from this blocking call first.
    QMetaObject::invokeMethod(
            this,
            [this, pController]() { openController(pController); },
            Qt::QueuedConnection);
}

// static
QList<QString> ControllerManager::getMappingPaths(UserSettingsPointer pConfig) {
    QList<QString> scriptPaths;
    scriptPaths.append(userMappingsPath(pConfig));
    scriptPaths.append(resourceMappingsPath(pConfig));
    return scriptPaths;
}
