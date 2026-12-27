#pragma once

#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>
#include <memory>

class QSocketNotifier;
typedef struct _snd_seq snd_seq_t;

/// Notices when MIDI devices are plugged in or unplugged on Linux.
///
/// PortMidi only looks for devices when it is initialized and doesn't report
/// changes. This class listens to the announcements of the ALSA sequencer,
/// which PortMidi uses on Linux, and tells when PortMidi would find something
/// else than before. It costs nothing while no device changes.
class AlsaSequencerMonitor : public QObject {
    Q_OBJECT
  public:
    explicit AlsaSequencerMonitor(QObject* pParent = nullptr);
    ~AlsaSequencerMonitor() override;

  signals:
    /// Emitted once the devices have settled after a change.
    /// @param removedPorts names of all ports that disappeared, including
    /// those that are back already
    void devicesChanged(const QSet<QString>& removedPorts);

  private slots:
    void slotReadEvents();
    void slotSettled();

  private:
    struct Port {
        int client;
        int port;
        unsigned int capability;
        QString name;

        bool operator==(const Port& other) const = default;
    };

    QList<Port> queryPorts() const;

    snd_seq_t* m_pSequencer;
    std::unique_ptr<QSocketNotifier> m_pNotifier;
    QTimer m_settleTimer;
    QList<Port> m_ports;
    QSet<QString> m_removedPorts;
    bool m_eventsLost;
};
