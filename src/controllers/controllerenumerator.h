#pragma once

#include <QList>
#include <QObject>

class Controller;

/// Base class handling discovery and enumeration of DJ controllers.
///
/// This class handles discovery and enumeration of DJ controllers and
/// must be inherited by a class that implements it on some API.
class ControllerEnumerator : public QObject {
    Q_OBJECT
  public:
    ControllerEnumerator();
    // In this function, the inheriting class must delete the Controllers it
    // creates
    virtual ~ControllerEnumerator();

    virtual QList<Controller*> queryDevices() = 0;

    // Sub-classes return true here if their devices must be polled to get data
    // from the controller.
    virtual bool needPolling() {
        return false;
    }

    /// Controllers that changed while Mixxx is running. Controllers are never
    /// deleted before the enumerator, so pointers to an unplugged controller
    /// stay valid and it is the same object after it has been plugged in again.
    struct DeviceChanges {
        /// Seen for the first time
        QList<Controller*> added;
        /// Unplugged
        QList<Controller*> removed;
        /// Plugged in again, may be open if it was unplugged only briefly
        QList<Controller*> returned;
    };

    /// Update the controllers after deviceChangeDetected(), without interrupting
    /// controllers that are still connected.
    virtual DeviceChanges rescanDevices() {
        return {};
    }

  signals:
    /// A device has been plugged in or unplugged. Only emitted by enumerators
    /// that implement rescanDevices().
    void deviceChangeDetected();
};
