#pragma once

#include <portmidi.h>

#include <QSet>

#include "controllers/midi/midienumerator.h"
#include "preferences/usersettings.h"

class PortMidiController;

/// This class handles discovery and enumeration of DJ controllers that appear under the PortMIDI cross-platform API.
class PortMidiEnumerator : public MidiEnumerator {
    Q_OBJECT
  public:
    PortMidiEnumerator(UserSettingsPointer pConfig);
    ~PortMidiEnumerator() override;

    QList<Controller*> queryDevices() override;
    DeviceChanges rescanDevices() override;

  private:
    /// An input device and the output device that belongs to it, if any
    struct DevicePair {
        const PmDeviceInfo* pInputInfo;
        const PmDeviceInfo* pOutputInfo;
        int inputIndex;
        int outputIndex;
    };

    QList<DevicePair> findDevicePairs() const;
    PortMidiController* createController(const DevicePair& devicePair);

    QList<PortMidiController*> m_devices;
    /// Devices that have been unplugged since the last scan, including those
    /// that are back already
    QSet<QString> m_removedDeviceNames;
    UserSettingsPointer m_pConfig;
};

// For testing.
bool shouldLinkInputToOutput(const QString& input_name,
        const QString& output_name);
