#include "controllers/midi/alsasequencermonitor.h"

#include <alsa/asoundlib.h>

#include <QSocketNotifier>
#include <QtDebug>
#include <chrono>
#include <utility>

#include "moc_alsasequencermonitor.cpp"

namespace {
// A device announces its ports one by one. Wait until it is complete.
constexpr std::chrono::milliseconds kAddedSettleTime(250);
// React quickly to an unplugged device. Until PortMidi is reinitialized, sending
// to it fails and may also affect messages to other controllers.
constexpr std::chrono::milliseconds kRemovedSettleTime(20);
} // namespace

AlsaSequencerMonitor::AlsaSequencerMonitor(QObject* pParent)
        : QObject(pParent),
          m_pSequencer(nullptr),
          m_settleTimer(this),
          m_eventsLost(false) {
    m_settleTimer.setSingleShot(true);
    connect(&m_settleTimer, &QTimer::timeout, this, &AlsaSequencerMonitor::slotSettled);

    int err = snd_seq_open(&m_pSequencer, "default", SND_SEQ_OPEN_DUPLEX, SND_SEQ_NONBLOCK);
    if (err < 0) {
        m_pSequencer = nullptr;
        qWarning() << "Can't watch for MIDI controllers being plugged in:"
                   << snd_strerror(err);
        return;
    }
    snd_seq_set_client_name(m_pSequencer, "Mixxx controller monitor");

    // Not subscribable for others, so it isn't listed as a MIDI device.
    const int port = snd_seq_create_simple_port(m_pSequencer,
            "announcements",
            SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_NO_EXPORT,
            SND_SEQ_PORT_TYPE_APPLICATION);
    err = port < 0 ? port
                   : snd_seq_connect_from(m_pSequencer,
                             port,
                             SND_SEQ_CLIENT_SYSTEM,
                             SND_SEQ_PORT_SYSTEM_ANNOUNCE);
    pollfd descriptor{};
    if (err >= 0 && snd_seq_poll_descriptors(m_pSequencer, &descriptor, 1, POLLIN) != 1) {
        err = -EIO;
    }
    if (err < 0) {
        qWarning() << "Can't watch for MIDI controllers being plugged in:"
                   << snd_strerror(err);
        return;
    }

    m_ports = queryPorts();
    m_pNotifier = std::make_unique<QSocketNotifier>(descriptor.fd, QSocketNotifier::Read);
    connect(m_pNotifier.get(),
            &QSocketNotifier::activated,
            this,
            &AlsaSequencerMonitor::slotReadEvents);
}

AlsaSequencerMonitor::~AlsaSequencerMonitor() {
    m_pNotifier.reset();
    if (m_pSequencer) {
        snd_seq_close(m_pSequencer);
    }
}

QList<AlsaSequencerMonitor::Port> AlsaSequencerMonitor::queryPorts() const {
    QList<Port> ports;
    snd_seq_client_info_t* pClientInfo;
    snd_seq_port_info_t* pPortInfo;
    snd_seq_client_info_alloca(&pClientInfo);
    snd_seq_port_info_alloca(&pPortInfo);

    // ALSA stores the ID of the thread that has opened the client, not of the
    // process. PortMidi is initialized in the same thread as this object, so
    // its client has the same ID as ours.
    int ownPid = -1;
    if (snd_seq_get_client_info(m_pSequencer, pClientInfo) == 0) {
        ownPid = snd_seq_client_info_get_pid(pClientInfo);
    }

    snd_seq_client_info_set_client(pClientInfo, -1);
    while (snd_seq_query_next_client(m_pSequencer, pClientInfo) == 0) {
        const int client = snd_seq_client_info_get_client(pClientInfo);
        // Skip the ports that PortMidi creates for the devices we have opened.
        // They change with every rescan, which would cause an endless loop.
        // Clients of the kernel, i.e. real devices, have no valid ID.
        const int pid = snd_seq_client_info_get_pid(pClientInfo);
        if (client == SND_SEQ_CLIENT_SYSTEM || (pid > 0 && pid == ownPid)) {
            continue;
        }
        snd_seq_port_info_set_client(pPortInfo, client);
        snd_seq_port_info_set_port(pPortInfo, -1);
        while (snd_seq_query_next_port(m_pSequencer, pPortInfo) == 0) {
            // The same ports that PortMidi lists as devices
            const unsigned int capability = snd_seq_port_info_get_capability(pPortInfo) &
                    (SND_SEQ_PORT_CAP_SUBS_READ | SND_SEQ_PORT_CAP_SUBS_WRITE);
            if (capability == 0) {
                continue;
            }
            ports.append(Port{client,
                    snd_seq_port_info_get_port(pPortInfo),
                    capability,
                    QString::fromLocal8Bit(snd_seq_port_info_get_name(pPortInfo))});
        }
    }
    return ports;
}

void AlsaSequencerMonitor::slotReadEvents() {
    while (true) {
        snd_seq_event_t* pEvent = nullptr;
        const int err = snd_seq_event_input(m_pSequencer, &pEvent);
        if (err == -ENOSPC) {
            // Too many events at once, we don't know what we have missed.
            m_eventsLost = true;
            m_settleTimer.start(kAddedSettleTime);
            continue;
        }
        if (err == -EINTR) {
            continue;
        }
        if (err < 0 || !pEvent) {
            if (err != -EAGAIN) {
                qWarning() << "Stopped watching for MIDI controllers being plugged in:"
                           << snd_strerror(err);
                m_pNotifier->setEnabled(false);
            }
            return;
        }

        switch (pEvent->type) {
        case SND_SEQ_EVENT_CLIENT_EXIT:
        case SND_SEQ_EVENT_PORT_EXIT:
            for (const Port& port : std::as_const(m_ports)) {
                if (port.client == pEvent->data.addr.client &&
                        (pEvent->type == SND_SEQ_EVENT_CLIENT_EXIT ||
                                port.port == pEvent->data.addr.port)) {
                    m_removedPorts.insert(port.name);
                    m_settleTimer.start(kRemovedSettleTime);
                }
            }
            break;
        case SND_SEQ_EVENT_CLIENT_START:
        case SND_SEQ_EVENT_CLIENT_CHANGE:
        case SND_SEQ_EVENT_PORT_START:
        case SND_SEQ_EVENT_PORT_CHANGE:
            m_settleTimer.start(kAddedSettleTime);
            break;
        default:
            break;
        }
    }
}

void AlsaSequencerMonitor::slotSettled() {
    const QList<Port> ports = queryPorts();
    if (m_eventsLost) {
        // Assume that every device has been replugged
        for (const Port& port : std::as_const(m_ports)) {
            m_removedPorts.insert(port.name);
        }
        m_eventsLost = false;
    }
    // Other applications, and PortMidi itself, come and go as well.
    if (m_removedPorts.isEmpty() && ports == m_ports) {
        return;
    }
    m_ports = ports;
    emit devicesChanged(std::exchange(m_removedPorts, {}));
}
